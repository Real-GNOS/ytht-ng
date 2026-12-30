/*
 * atthttpd - web supervisor for ytht-ng.
 *
 * The historic atthttpd was a small static/attachment server with no
 * application logic of its own.  The web front end now lives in
 * web/server.js (Node.js + Express), so this process only starts it and keeps
 * it alive:
 *
 *   - locate a usable node(1) interpreter, or explain how to install one
 *   - fork+execv the Node server with the environment it expects
 *   - restart it when it dies, shut it down on SIGTERM/SIGINT
 *
 * Configuration is environment driven, so the supervisor needs no config file:
 *
 *   YTHT_WEB_PORT     listen port             (argv[1], default 8080)
 *   YTHT_WEB_HOST     bind address            (default 0.0.0.0)
 *   YTHT_WEB_SCRIPT   path to server.js       (default ./web/server.js)
 *   YTHT_WEB_ROOT     html/static root        (default <bbshome>/httpd/html)
 *   YTHT_BBS_HOME     bbs home                (default cwd)
 *   YTHT_CGI_BIN      cgi-bin directory       (default <webroot>/cgi-bin)
 *   YTHT_WEB_NODE     node binary             (default: first node in $PATH)
 *   YTHT_WEB_RESTART  restart on crash 1/0    (default 1)
 *
 * Rebuild with -DLEGACY_HTTPD to keep using the original built-in C server.
 */

#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>

#ifdef LEGACY_HTTPD
#include <sys/time.h>
#include <sys/resource.h>
#include "config.h"
#include "conn.h"
#include "sv_core.h"
#endif

#define DEFAULT_PORT "8080"
#define DEFAULT_SCRIPT "web/server.js"

static volatile sig_atomic_t stop_requested;
static volatile sig_atomic_t child_pid;

static void
on_signal(int sig)
{
	stop_requested = 1;
	if (child_pid > 0)
		kill((pid_t) child_pid, SIGTERM);
	(void) sig;
}

/* Look an executable up in $PATH, or accept an absolute path. */
static int
resolve_exec(const char *name, char *out, size_t outsz)
{
	char candidate[PATH_MAX];
	char *path, *copy, *save, *dir;
	struct stat st;

	if (!name || !*name)
		return -1;
	if (strchr(name, '/')) {
		if (stat(name, &st) == 0 && S_ISREG(st.st_mode) &&
		    access(name, X_OK) == 0) {
			snprintf(out, outsz, "%s", name);
			return 0;
		}
		return -1;
	}

	path = getenv("PATH");
	if (!path || !*path)
		path = "/usr/local/bin:/usr/bin:/bin";
	copy = strdup(path);
	if (!copy)
		return -1;
	for (dir = strtok_r(copy, ":", &save); dir;
	     dir = strtok_r(NULL, ":", &save)) {
		if (!*dir)
			continue;
		snprintf(candidate, sizeof (candidate), "%s/%s", dir, name);
		if (stat(candidate, &st) == 0 && S_ISREG(st.st_mode) &&
		    access(candidate, X_OK) == 0) {
			snprintf(out, outsz, "%s", candidate);
			free(copy);
			return 0;
		}
	}
	free(copy);
	return -1;
}

static int
is_readable(const char *p)
{
	return p && access(p, R_OK) == 0;
}

static void
install_hint(const char *why)
{
	fprintf(stderr,
		"\n"
		"ytht-ng web: %s\n"
		"\n"
		"Web 端现在由 Node.js + Express 提供服务，需要 Node.js 18 或更新版本。\n"
		"没有检测到可用的 node，请先安装，例如：\n"
		"\n"
		"  Debian/Ubuntu : sudo apt install nodejs npm\n"
		"  RHEL/Fedora   : sudo dnf install nodejs npm\n"
		"  Alpine        : sudo apk add nodejs npm\n"
		"  macOS (brew)  : brew install node\n"
		"  任意平台 nvm  : curl -o- "
		"https://raw.githubusercontent.com/nvm-sh/nvm/v0.40.1/install.sh | bash "
		"&& nvm install --lts\n"
		"\n"
		"安装后在 web/ 目录执行一次 `npm install`，再重新启动本站即可。\n"
		"若要继续使用旧的 C 版静态服务器，请用 -DLEGACY_HTTPD 重新编译。\n"
		"\n", why);
}

/* Best effort: show which node we are about to use. */
static void
probe_node_version(const char *node)
{
	char cmd[PATH_MAX + 32];
	char buf[128];
	FILE *fp;

	snprintf(cmd, sizeof (cmd), "\"%s\" -v 2>/dev/null", node);
	fp = popen(cmd, "r");
	if (!fp)
		return;
	if (fgets(buf, sizeof (buf), fp)) {
		buf[strcspn(buf, "\r\n")] = '\0';
		fprintf(stderr, "ytht-ng web: using node %s (%s)\n", buf, node);
	}
	pclose(fp);
}

static void
pick_script(char *out, size_t outsz)
{
	static const char *candidates[] = { DEFAULT_SCRIPT, "./web/server.js",
					    "../web/server.js", NULL };
	const char *env = getenv("YTHT_WEB_SCRIPT");
	int i;

	if (is_readable(env)) {
		snprintf(out, outsz, "%s", env);
		return;
	}
	for (i = 0; candidates[i]; i++) {
		if (is_readable(candidates[i])) {
			snprintf(out, outsz, "%s", candidates[i]);
			return;
		}
	}
	snprintf(out, outsz, "%s", DEFAULT_SCRIPT);
}

static void
setenv_default(const char *key, const char *value)
{
	if (!getenv(key) && value)
		setenv(key, value, 1);
}

static int
restart_enabled(void)
{
	const char *v = getenv("YTHT_WEB_RESTART");
	return !v || strcmp(v, "0") != 0;
}

int
main(int argc, char **argv)
{
	char node[PATH_MAX], script[PATH_MAX], cwd[PATH_MAX];
	struct sigaction sa;
	int status;
	const char *node_override;
	pid_t pid;

#ifdef LEGACY_HTTPD
	{
		struct rlimit rl;
		rl.rlim_cur = 40 * 1024 * 1024;
		rl.rlim_max = 80 * 1024 * 1024;
		setrlimit(RLIMIT_CORE, &rl);
		nice(1);
		sv_core_httpd();
	}
	return 0;
#endif

	if (!getcwd(cwd, sizeof (cwd)))
		snprintf(cwd, sizeof (cwd), ".");

	node_override = getenv("YTHT_WEB_NODE");
	if (resolve_exec(node_override ? node_override : "node", node,
			 sizeof (node)) < 0) {
		install_hint("没有找到 node 可执行文件");
		return 1;
	}

	pick_script(script, sizeof (script));
	if (!is_readable(script)) {
		fprintf(stderr,
			"ytht-ng web: 找不到 Node 服务器脚本 %s\n"
			"  用 YTHT_WEB_SCRIPT=/path/to/server.js 指定，"
			"或先在 web/ 目录执行 npm install。\n", script);
		return 1;
	}

	setenv_default("YTHT_WEB_PORT", argc > 1 ? argv[1] : DEFAULT_PORT);
	setenv_default("YTHT_BBS_HOME", cwd);
	setenv_default("YTHT_WEB_SCRIPT", script);
	setenv_default("YTHT_CGI_TIMEOUT", "30000");

	probe_node_version(node);
	fprintf(stderr, "ytht-ng web: port %s, script %s, bbshome %s\n",
		getenv("YTHT_WEB_PORT"), script, getenv("YTHT_BBS_HOME"));

	memset(&sa, 0, sizeof (sa));
	sa.sa_handler = on_signal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	while (!stop_requested) {
		char *args[3];

		args[0] = node;
		args[1] = script;
		args[2] = NULL;

		pid = fork();
		if (pid < 0) {
			perror("ytht-ng web: fork");
			return 1;
		}
		if (pid == 0) {
			execv(node, args);
			execvp("node", args);
			fprintf(stderr, "ytht-ng web: execv %s failed: %s\n",
				node, strerror(errno));
			_exit(127);
		}
		child_pid = pid;

		while (waitpid(pid, &status, 0) < 0) {
			if (errno != EINTR)
				break;
		}
		child_pid = 0;
		if (stop_requested)
			break;

		if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
			install_hint("node 启动失败（execv 返回 127）");
			return 1;
		}

		fprintf(stderr,
			"ytht-ng web: server 退出 (status=0x%x), %s\n", status,
			restart_enabled() ? "1 秒后重启" : "不重启");
		if (!restart_enabled())
			break;
		sleep(1);
	}

	return 0;
}
