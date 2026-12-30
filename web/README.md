# ytht-ng web front end

`atthttpd` 只负责“启动”，真正的 Web 服务在 Node.js + Express 里。

```
bbsd（BBS 主进程）
  └── atthttpd（supervisor，C）
        └── fork + execv  node  web/server.js   ← Express 应用
```

## 为什么换成 Express

旧的 `atthttpd` 是一台 900 行的迷你 HTTP 服务器：只做静态文件、文章内附件两件事，
没有任何业务逻辑。换成 Express 之后，同等功能可以顺手用上一堆现代特性：

| 能力 | 旧 atthttpd | 现在 |
| --- | --- | --- |
| 静态文件 | 手写 read/write 循环 | `express.static`：ETag、Last-Modified、条件请求、`Cache-Control` |
| 压缩 | 无 | `compression`（gzip / br 协商） |
| 附件 | 固定 `HTTP/1.0`、无续传 | 流式输出 + `Range`（206/416）+ 强 ETag + `Content-Disposition` |
| 动态页面 | 交给外部 CGI 服务器 | 内置 `/cgi-bin/*` 桥，直接 spawn `nju09` 二进制 |
| 日志 | printf | 带耗时、状态码、真实 IP 的访问日志 |
| 错误页 | 404 纯文本 | HTML5 错误页，`nosniff` / `Referrer-Policy` 安全头 |
| 进程守护 | 无 | supervisor：崩溃 1 秒后自动重启，SIGTERM 优雅停机 |

## 运行

```sh
cd web
npm install          # 一次即可
node server.js       # 或交给 atthttpd 拉起
```

`atthttpd` 的用法（它就是 supervisor）：

```sh
./atthttpd 8080      # 端口可选
```

没装 node 时会直接给出安装提示，而不是静默失败：

```
ytht-ng web: 没有找到 node 可执行文件
Web 端现在由 Node.js + Express 提供服务，需要 Node.js 18 或更新版本。
  Debian/Ubuntu : sudo apt install nodejs npm
  ...
```

## 环境变量

| 变量 | 默认 | 说明 |
| --- | --- | --- |
| `YTHT_WEB_PORT` | `8080`（argv[1] 优先） | 监听端口 |
| `YTHT_WEB_HOST` | `0.0.0.0` | 绑定地址 |
| `YTHT_WEB_ROOT` | `<bbshome>/httpd/html` → `<bbshome>/html` → `<bbshome>` | 静态根 |
| `YTHT_BBS_HOME` | 当前目录 | 含 `boards/` 的 BBS 根 |
| `YTHT_CGI_BIN` | `<webroot>/cgi-bin` | CGI 二进制目录 |
| `YTHT_CGI_TIMEOUT` | `30000` | CGI 墙钟上限（毫秒），超时 SIGKILL |
| `YTHT_WEB_NODE` | `$PATH` 里第一个 `node` | 指定解释器 |
| `YTHT_WEB_SCRIPT` | `web/server.js` | 指定 `server.js` |
| `YTHT_WEB_RESTART` | `1` | 崩溃是否自动重启 |

## 路由

| 路径 | 行为 |
| --- | --- |
| `/status` | JSON：版本、node 版本、uptime、解析出的目录、CGI 是否存在 |
| `/attach/bbscon/?B=&F=&attachpos=&attachname=` | 老模板用的附件链接（文章内嵌附件） |
| `/attach/<board>/<file>/<pos>/<name>` | 同一件事的 REST 形态 |
| `/cgi-bin/<name>` | spawn `<cgi-bin>/<name>`，翻译 `Status:` / `Location:` / `Set-Cookie:`，其余 stdout 直通 |
| 其它 | `express.static`，命中不到就 404 页 |

## 附件格式

文章文件里，`attachpos` 指向的是一个 `0x00` 哨兵字节，紧跟 4 字节大端长度，然后才是
附件负载。Express 这里只读不写，支持 `Range` 断点续传（老代码只能整段吐出来）。

## CGI 桥

CGI 仍然由 `nju09` 那批 C 程序实现，Node 负责把请求翻译成 CGI 环境变量
（`REQUEST_METHOD`、`QUERY_STRING`、`CONTENT_LENGTH`、`HTTP_*`…），这与 Apache 的
`mod_cgi` 行为一致。好处是 160 个 CGI 一行不用改就能跑在 Express 后面；
坏处是每个请求一次 fork，重了以后可以再换成常驻进程或 FastCGI。

## 与 PTT 的 pttweb 对比

PTT 的官方 Web 前端确实是用 Go 写的：`github.com/ptt/pttweb`，README 里写着
"In production on http://www.ptt.cc/"，MIT 许可，能力包括版面列表、文章阅读、
ANSI 彩色渲染、模板、18 禁年龄确认，另有 `cache`（进程内 + 外部缓存）、
`gate`（并发闸门）、`pushstream`（推送流）、`atomfeed` 等包。

它敢直接重写，是因为 PTT 的新核心 `pttbbs` 本身就是 Go，并且暴露成
`go-pttbbs` 库（`bbs.LoadGeneralArticles`、`GetArticle` 之类），pttweb 直接调库读
BBS 数据、在 Go 里渲染 HTML，完全不走 CGI。

我们的情况不同：`nju09` 的 160 个 CGI 是 C 写的、成熟的，而且直接操作共享内存和
`.DIR` 二进制。所以这一版选的是"外壳换新、内核不动"：

- 现在：Express 管 HTTP（压缩、条件请求、Range、日志、错误页），CGI 原样跑；
- 下一步若要贴近 pttweb 的形态：在 Node（或 Go）里直接读 `boards/*/.DIR` 与文章文件，
  把最热的 `bbsindex` / `bbsdoc` / `bbscon` / `bbsboa` 换成原生处理器，长尾 CGI 继续走桥。

Go 的优势是单二进制部署、`net/http` 标准库就够用，还有 pttweb 现成的实现可抄；
Node 的优势是模板/CSS 生态更贴近前端、改版快。两条路在本仓库里并不冲突。
