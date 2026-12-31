#!/usr/bin/env node
'use strict';

/*
 * ytht-ng web front end.
 *
 * Replaces the old atthttpd role (a tiny static/attachment server with no
 * application logic) with an Express process:
 *
 *   - static files out of the html root, with ETag / Last-Modified / gzip
 *   - /attach/bbscon/...  article attachments, streamed, with HTTP Range
 *   - /cgi-bin/<name>     bridge to the existing nju09 CGI binaries
 *   - /status             small JSON health/info endpoint
 *
 * Everything is configured through the environment so that the C supervisor
 * (atthttpd/main.c) can fork+exec this process without a config file:
 *
 *   YTHT_WEB_PORT     listen port                (default 8080)
 *   YTHT_WEB_HOST     bind address               (default 0.0.0.0)
 *   YTHT_WEB_ROOT     html/static root           (default <bbshome>/httpd/html)
 *   YTHT_BBS_HOME     bbs home, holds boards/    (default cwd)
 *   YTHT_CGI_BIN      cgi-bin directory          (default <webroot>/cgi-bin)
 *   YTHT_CGI_TIMEOUT  cgi wall clock limit in ms (default 30000)
 *   YTHT_WEB_MAGIC    url_parse() magic prefix     (default Ytht.Net)
 */

const fs = require('fs');
const path = require('path');
const { spawn } = require('child_process');

const express = require('express');
const compression = require('compression');

const VERSION = '0.1.0';
const STARTED_AT = Date.now();

/* ------------------------------------------------------------------ config */

function firstExisting(candidates, fallback) {
	for (const p of candidates) {
		try {
			if (fs.statSync(p).isDirectory()) return p;
		} catch (e) {
			/* keep looking */
		}
	}
	return fallback;
}

const bbsHome = path.resolve(process.env.YTHT_BBS_HOME || process.cwd());
const webRoot = path.resolve(
	process.env.YTHT_WEB_ROOT ||
		firstExisting(
			[path.join(bbsHome, 'httpd/html'), path.join(bbsHome, 'html')],
			bbsHome
		)
);
const cgiBin = path.resolve(
	process.env.YTHT_CGI_BIN || path.join(webRoot, 'cgi-bin')
);

const config = {
	port: Number(process.env.YTHT_WEB_PORT || 8080),
	host: process.env.YTHT_WEB_HOST || '0.0.0.0',
	bbsHome,
	webRoot,
	cgiBin,
	cgiTimeout: Number(process.env.YTHT_CGI_TIMEOUT || 30000),
	/* YTHT 的 url_parse() 只认 "/<SMAGIC>/<applet>[/...]" 这种 URL，
	 * 所以桥在转发时必须把 SCRIPT_URL/REQUEST_URI 改写成这个形状。 */
	magic: process.env.YTHT_WEB_MAGIC || 'Ytht.Net',
	/* YTHT 只装一个多入口二进制 www（attach/regimage 是它的软链）。cgi-bin
	 * 里没有对应名字时，回退到这个主程序，applet 仍由 SCRIPT_URL 决定。 */
	mainCgi: process.env.YTHT_CGI_MAIN || 'www',
	maxBody: 64 * 1024 * 1024,
};

/* -------------------------------------------------------------- mimetypes */

/* Mirrors atthttpd/mimetype.c so attachment links keep the same types. */
const MIME = new Map(
	Object.entries({
		'.html': 'text/html; charset=utf-8',
		'.htm': 'text/html; charset=utf-8',
		'.xhtml': 'application/xhtml+xml',
		'.xht': 'application/xhtml+xml',
		'.xml': 'text/xml; charset=utf-8',
		'.txt': 'text/plain; charset=utf-8',
		'.css': 'text/css; charset=utf-8',
		'.js': 'text/javascript; charset=utf-8',
		'.json': 'application/json; charset=utf-8',
		'.jpg': 'image/jpeg',
		'.jpeg': 'image/jpeg',
		'.bmp': 'image/bmp',
		'.gif': 'image/gif',
		'.png': 'image/png',
		'.webp': 'image/webp',
		'.svg': 'image/svg+xml',
		'.pcx': 'image/pcx',
		'.au': 'audio/basic',
		'.wav': 'audio/wav',
		'.mid': 'audio/midi',
		'.midi': 'audio/midi',
		'.mp3': 'audio/mpeg',
		'.avi': 'video/x-msvideo',
		'.mov': 'video/quicktime',
		'.qt': 'video/quicktime',
		'.mpeg': 'video/mpeg',
		'.mpe': 'video/mpeg',
		'.mp4': 'video/mp4',
		'.webm': 'video/webm',
		'.vrml': 'model/vrml',
		'.wrl': 'model/vrml',
		'.pac': 'application/x-ns-proxy-autoconfig',
		'.swf': 'application/x-shockwave-flash',
	})
);

function mimeOf(name) {
	return MIME.get(path.extname(String(name || '')).toLowerCase()) ||
		'application/octet-stream';
}

/* ------------------------------------------------------------------- app */

const app = express();
app.disable('x-powered-by');
app.set('trust proxy', true);

app.use(compression());
app.use((req, res, next) => {
	req.startAt = process.hrtime.bigint();
	res.setHeader('X-Content-Type-Options', 'nosniff');
	res.setHeader('Referrer-Policy', 'same-origin');
	res.on('finish', () => {
		const ms = Number(process.hrtime.bigint() - req.startAt) / 1e6;
		console.log(
			`${new Date().toISOString()} ${req.ip} ${req.method} ${req.originalUrl} ` +
				`${res.statusCode} ${ms.toFixed(1)}ms`
		);
	});
	next();
});

/* --------------------------------------------------------------- /status */

app.get('/status', (req, res) => {
	res.json({
		name: 'ytht-ng-web',
		version: VERSION,
		node: process.version,
		uptime_s: Math.round((Date.now() - STARTED_AT) / 1000),
		pid: process.pid,
		bbs_home: bbsHome,
		web_root: webRoot,
		cgi_bin: cgiBin,
		cgi_available: fs.existsSync(cgiBin),
	});
});

/* ------------------------------------------------ article attachments -- */

/*
 * Two URL shapes, both used by the historic templates:
 *   /attach/bbscon/?B=<board>&F=<file>&attachpos=<pos>&attachname=/x.jpg
 *   /attach/<board>/<file>/<pos>/<name.ext>
 *
 * On disk an article is: ... 0x00 <pos> <4 byte big endian size> <payload>.
 * We only ever read, never rewrite.
 */
function parseAttach(req) {
	const url = req.originalUrl.split('?')[0];
	const query = req.query || {};
	let board, file, pos, name;

	if (url.startsWith('/attach/bbscon')) {
		board = query.B;
		file = query.F;
		pos = query.attachpos;
		name = query.attachname;
		if (typeof name === 'string' && name.startsWith('/')) name = name.slice(1);
	} else {
		const parts = url.split('/').filter(Boolean).slice(1); /* drop "attach" */
		if (parts.length < 4) return null;
		[board, file, pos] = parts;
		name = decodeURIComponent(parts.slice(3).join('/'));
	}

	if (!board || !file || pos === undefined || !name) return null;
	board = String(board);
	file = String(file);
	name = String(name);
	if (!/^[A-Za-z0-9_.@-]+$/.test(board)) return null;
	if (!/^[MG]\.[A-Za-z0-9.]+$/.test(file)) return null;
	const offset = Number(pos);
	if (!Number.isInteger(offset) || offset < 1) return null;
	name = path.basename(name);
	if (!name || name === '.' || name === '..') return null;
	return { board, file, offset, name };
}

function sendError(res, status, title, detail) {
	res.status(status).type('html').send(`<!DOCTYPE html>
<html lang="zh-CN"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>${status} ${title}</title>
<style>body{font:16px/1.6 -apple-system,"Segoe UI","Noto Sans CJK SC","Microsoft YaHei",sans-serif;margin:0;padding:3rem 1.5rem;background:#f5f6f8;color:#222}
h1{font-size:1.4rem;margin:0 0 .75rem}p{color:#555;margin:.25rem 0}
code{background:#eceef1;padding:.1rem .35rem;border-radius:4px}</style></head>
<body><h1>${status} ${title}</h1><p>${detail}</p></body></html>`);
}

/* Never throw just because the socket is already gone or answered. */
function fail(res, status, title, detail) {
	if (res.writableEnded || res.destroyed || res.headersSent) {
		if (!res.writableEnded) res.end();
		return;
	}
	sendError(res, status, title, detail);
}

async function serveAttachment(req, res, next) {
	const info = parseAttach(req);
	if (!info) return fail(res, 404, '找不到附件', '附件链接不完整。');

	const articlePath = path.join(config.bbsHome, 'boards', info.board, info.file);
	let fh;
	try {
		fh = await fs.promises.open(articlePath, 'r');
	} catch (e) {
		return fail(res, 404, '找不到附件', '文章文件不存在。');
	}

	let size, start, mtime;
	try {
		const st = await fh.stat();
		mtime = st.mtimeMs;
		const header = Buffer.alloc(5);
		const { bytesRead } = await fh.read(header, 0, 5, info.offset - 1);
		if (bytesRead < 5 || header[0] !== 0) {
			return fail(res, 404, '附件损坏', '文章内的附件索引无效。');
		}
		size = header.readUInt32BE(1);
		start = info.offset + 4;
		if (start + size > st.size) {
			return fail(res, 404, '附件损坏', '附件长度超出文件范围。');
		}
	} finally {
		await fh.close().catch(() => {});
	}

	const etag = `"${info.file}-${size}-${Math.trunc(mtime)}"`;
	res.setHeader('Content-Type', mimeOf(info.name));
	res.setHeader('Cache-Control', 'public, max-age=86400');
	res.setHeader('ETag', etag);
	res.setHeader('Accept-Ranges', 'bytes');
	res.setHeader(
		'Content-Disposition',
		`inline; filename*=UTF-8''${encodeURIComponent(info.name)}`
	);

	if (req.headers['if-none-match'] === etag) {
		res.status(304).end();
		return;
	}

	let from = 0;
	let to = size - 1;
	const range = req.headers.range;
	if (range) {
		const m = /^bytes=(\d*)-(\d*)$/.exec(String(range).trim());
		if (m) {
			if (m[1] !== '') from = Number(m[1]);
			if (m[2] !== '') to = Number(m[2]);
			if (!Number.isFinite(from) || !Number.isFinite(to) || from > to || from >= size) {
				res.status(416).setHeader('Content-Range', `bytes */${size}`);
				return res.end();
			}
			res.status(206);
			res.setHeader('Content-Range', `bytes ${from}-${to}/${size}`);
		}
	}
	res.setHeader('Content-Length', String(to - from + 1));

	if (req.method === 'HEAD') {
		res.end();
		return;
	}

	const stream = fs.createReadStream(articlePath, {
		start: start + from,
		end: start + to,
	});
	stream.on('error', (err) => {
		console.error('attachment stream error:', err.message);
		res.destroy(err);
	});
	stream.pipe(res);
}

app.use('/attach', serveAttachment);

/* ------------------------------------------------------------ CGI bridge */

const HOP_BY_HOP = new Set([
	'connection',
	'keep-alive',
	'proxy-authenticate',
	'proxy-authorization',
	'te',
	'trailer',
	'transfer-encoding',
	'upgrade',
	'host',
	'content-length',
]);

function cgiEnv(req, script) {
	const env = {};
	for (const [k, v] of Object.entries(process.env)) env[k] = v;

	env.GATEWAY_INTERFACE = 'CGI/1.1';
	env.SERVER_SOFTWARE = `ytht-ng-web/${VERSION}`;
	env.SERVER_PROTOCOL = req.protocol.toUpperCase() + '/' + req.httpVersion;
	env.SERVER_NAME = req.hostname || 'localhost';
	env.SERVER_PORT = String(config.port);
	env.REQUEST_METHOD = req.method;
	env.SCRIPT_NAME = '/cgi-bin/' + script;
	env.SCRIPT_FILENAME = path.join(config.cgiBin, script);
	env.PATH_INFO = '';
	env.QUERY_STRING = req.originalUrl.split('?')[1] || '';
	/* nju09 的 url_parse() 读 SCRIPT_URL，退化时读 REQUEST_URI；两者都必须是
	 * YTHT 自己的 /Ytht.Net/<applet> 形式，否则会落进"没有实现的功能"分支。 */
	env.SCRIPT_URL = '/' + config.magic + '/' + script;
	env.REQUEST_URI = env.SCRIPT_URL;
	env.REMOTE_ADDR = req.ip || '';
	env.REMOTE_PORT = String((req.socket && req.socket.remotePort) || '');
	env.DOCUMENT_ROOT = config.webRoot;
	env.BBSHOME = config.bbsHome;

	if (req.headers['content-type'])
		env.CONTENT_TYPE = req.headers['content-type'];
	if (req.headers['content-length'])
		env.CONTENT_LENGTH = req.headers['content-length'];
	for (const [k, v] of Object.entries(req.headers)) {
		if (HOP_BY_HOP.has(k.toLowerCase())) continue;
		env['HTTP_' + k.toUpperCase().replace(/-/g, '_')] = Array.isArray(v) ?
			v.join(', ') :
			String(v);
	}
	return env;
}

function readBody(req) {
	return new Promise((resolve, reject) => {
		const chunks = [];
		let total = 0;
		req.on('data', (c) => {
			total += c.length;
			if (total > config.maxBody) {
				reject(new Error('请求体超过上限'));
				req.destroy();
				return;
			}
			chunks.push(c);
		});
		req.on('end', () => resolve(Buffer.concat(chunks)));
		req.on('error', reject);
	});
}

/*
 * Legacy CGI speaks "NPH-lite": headers, blank line, body, all on stdout.
 * We read the header block, translate Status:/Location:/Set-Cookie, then pipe
 * the rest of stdout straight to the client.
 */
function resolveCgiBinary(script) {
	const direct = path.join(config.cgiBin, script);
	try {
		fs.accessSync(direct, fs.constants.X_OK);
		return direct;
	} catch (e) {
		/* fall through to the multi-entry binary */
	}
	const main = path.join(config.cgiBin, config.mainCgi);
	try {
		fs.accessSync(main, fs.constants.X_OK);
		return main;
	} catch (e) {
		return null;
	}
}

function serveCgi(req, res, script) {
	const binary = resolveCgiBinary(script);
	if (!binary) {
		return Promise.resolve(
			fail(
				res,
				502,
				'CGI 未安装',
				`<code>${path.join(config.cgiBin, script)}</code> 不存在，也没有可回退的 <code>${config.mainCgi}</code>。`
			)
		);
	}

	return readBody(req).then(
		(body) =>
			new Promise((resolve) => {
				const child = spawn(binary, [], {
					env: cgiEnv(req, script),
					cwd: config.bbsHome,
					stdio: ['pipe', 'pipe', 'pipe'],
				});

				let headerBuf = Buffer.alloc(0);
				let headersDone = false;
				let stderr = '';
				let killed = false;
				let answered = false;
				const answer = (st, t, d) => {
					if (answered) return;
					answered = true;
					fail(res, st, t, d);
				};

				const timer = setTimeout(() => {
					killed = true;
					child.kill('SIGKILL');
				}, config.cgiTimeout);

				const finish = () => {
					clearTimeout(timer);
					if (!res.writableEnded) res.end();
					resolve();
				};

				child.on('error', (err) => {
					clearTimeout(timer);
					if (err.code === 'ENOENT') {
						answer(
							502,
							'CGI 未安装',
							`没有找到 <code>${path.join(config.cgiBin, script)}</code>。先构建 nju09 再重试。`
						);
					} else {
						answer(502, 'CGI 启动失败', err.message);
					}
					resolve();
				});

				child.stderr.on('data', (d) => {
					if (stderr.length < 8192) stderr += d.toString();
				});

				child.stdout.on('data', (chunk) => {
					if (res.destroyed || res.writableEnded) return;
					if (headersDone) {
						res.write(chunk);
						return;
					}
					headerBuf = Buffer.concat([headerBuf, chunk]);
					const sep = headerBuf.indexOf('\r\n\r\n') >= 0 ?
						{ idx: headerBuf.indexOf('\r\n\r\n'), len: 4 } :
						headerBuf.indexOf('\n\n') >= 0 ?
						{ idx: headerBuf.indexOf('\n\n'), len: 2 } :
						null;
					if (!sep) return;

					headersDone = true;
					const head = headerBuf.slice(0, sep.idx).toString('utf8');
					const rest = headerBuf.slice(sep.idx + sep.len);

					let status = 200;
					let location = null;
					for (const line of head.split(/\r?\n/)) {
						if (!line || !line.includes(':')) continue;
						const i = line.indexOf(':');
						const key = line.slice(0, i).trim();
						const value = line.slice(i + 1).trim();
						const lower = key.toLowerCase();
						if (lower === 'status') {
							const code = parseInt(value, 10);
							if (code) status = code;
						} else if (lower === 'location') {
							location = value;
						} else if (lower === 'set-cookie') {
							res.append('Set-Cookie', value);
						} else if (lower === 'content-type') {
							res.setHeader('Content-Type', value);
						} else if (lower === 'content-length') {
							res.setHeader('Content-Length', value);
						} else if (!HOP_BY_HOP.has(lower) && !lower.startsWith('http/')) {
							res.setHeader(key, value);
						}
					}
					if (location && status === 200) status = 302;
					res.status(status);
					if (location) res.setHeader('Location', location);
					res.setHeader('Cache-Control', 'no-store');
					if (rest.length) res.write(rest);
				});

				child.stdout.on('end', finish);

				child.on('close', (code, signal) => {
					clearTimeout(timer);
					if (!headersDone) {
						const why = killed ?
							'CGI 超时' :
							`CGI 异常退出 (${signal || code})`;
						answer(
							502,
							why,
							`<pre>${(stderr || '无输出').replace(/[<>&]/g, (c) => ({ '<': '&lt;', '>': '&gt;', '&': '&amp;' })[c])}</pre>`
						);
					}
					resolve();
				});

				res.on('close', () => {
					if (!child.killed) child.kill('SIGKILL');
				});

				child.stdin.end(body);
			})
	);
}

app.use('/cgi-bin', (req, res, next) => {
	const script = decodeURIComponent(req.path.replace(/^\/+/, ''));
	if (!/^[A-Za-z0-9_.-]+$/.test(script)) {
		return fail(res, 404, '找不到 CGI', '脚本名不合法。');
	}
	serveCgi(req, res, script).catch((err) => {
		console.error('cgi bridge error:', err.message);
		fail(res, 500, 'CGI 调用失败', err.message);
	});
});

/* -------------------------------------------------------------- static -- */

app.use(
	express.static(config.webRoot, {
		index: ['index.html', 'index.htm'],
		etag: true,
		lastModified: true,
		maxAge: '1h',
		setHeaders(res, filePath) {
			if (/\.html?$/i.test(filePath)) {
				res.setHeader('Cache-Control', 'no-cache');
			}
		},
	})
);

app.use((req, res) => {
	fail(res, 404, '页面不存在', `没有 <code>${req.path}</code> 这个资源。`);
});

/* eslint-disable-next-line no-unused-vars */
app.use((err, req, res, next) => {
	console.error('unhandled error:', err && err.message);
	if (res.headersSent) {
		res.destroy();
		return;
	}
	fail(res, 500, '服务器内部错误', '请求处理失败，请稍后重试。');
});

/* --------------------------------------------------------------- server */

const server = app.listen(config.port, config.host, () => {
	console.log(
		`ytht-ng-web ${VERSION} on http://${config.host}:${config.port} ` +
			`(root=${config.webRoot}, bbshome=${config.bbsHome}, cgi=${config.cgiBin})`
	);
});

function shutdown(sig) {
	console.log(`${sig} received, closing listener`);
	server.close(() => process.exit(0));
	setTimeout(() => process.exit(0), 5000).unref();
}

process.on('SIGTERM', () => shutdown('SIGTERM'));
process.on('SIGINT', () => shutdown('SIGINT'));

module.exports = app;
