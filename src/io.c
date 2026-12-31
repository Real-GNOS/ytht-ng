 /*
    Pirate Bulletin Board System
    Copyright (C) 1990, Edward Luke, lush@Athena.EE.MsState.EDU
    Eagles Bulletin Board System
    Copyright (C) 1992, Raymond Rocker, rocker@rock.b11.ingr.com
    Guy Vega, gtvega@seabass.st.usm.edu
    Dominic Tynes, dbtynes@seabass.st.usm.edu
    Copyright (C) 1999, KCN,Zhou Lin, kcn@cic.tsinghua.edu.cn

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 1, or (at your option)
    any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
  */

#include "bbs.h"
#include "bbstelnet.h"
#include "edit.h"
#include <unicode/uchar.h>
#include <unicode/utf8.h>


/* ---- UTF-8 editing helpers backed by libicu ---- */
int
ed_utf8_expected(unsigned char c)
{
	if (c < 0x80)
		return 1;
	if (c >= 0xC2 && c <= 0xDF)
		return 2;
	if (c >= 0xE0 && c <= 0xEF)
		return 3;
	if (c >= 0xF0 && c <= 0xF4)
		return 4;
	return 0;
}

int
ed_utf8_decode(const char *s, int len, unsigned int *cp)
{
	int32_t i = 0;
	UChar32 c;
	if (len <= 0)
		return 0;
	U8_NEXT((const uint8_t *)s, i, len, c);
	if (i <= 0 || c < 0)
		return -1;
	if (cp)
		*cp = (unsigned int)c;
	return (int)i;
}

int
ed_utf8_encode(unsigned int cp, char *out, int outsize)
{
	int32_t i = 0;
	int err = 0;
	if (cp > 0x10FFFF || outsize <= 0)
		return 0;
	U8_APPEND((uint8_t *)out, i, outsize, (UChar32)cp, err);
	if (err)
		return 0;
	return (int)i;
}

int
ed_utf8_width_cp(unsigned int cp)
{
	UChar32 c = (UChar32)cp;
	int32_t ea, gc;
	if (cp == '\t')
		return 8;
	if (cp < 0x20 || cp == 0x7F)
		return 1;
	ea = u_getIntPropertyValue(c, UCHAR_EAST_ASIAN_WIDTH);
	if (ea == U_EA_WIDE || ea == U_EA_FULLWIDTH)
		return 2;
	if (u_getCombiningClass(c) != 0)
		return 0;
	gc = u_getIntPropertyValue(c, UCHAR_GENERAL_CATEGORY);
	if (gc == U_FORMAT_CHAR || gc == U_NON_SPACING_MARK || gc == U_ENCLOSING_MARK)
		return 0;
	return 1;
}

int
ed_utf8_str_width(const char *s, int len)
{
	int i = 0, w = 0;
	while (i < len) {
		unsigned int cp;
		int n;
		if (s[i] == '\t') {
			w = (w + 8) / 8 * 8;
			i++;
			continue;
		}
		n = ed_utf8_decode(s + i, len - i, &cp);
		if (n <= 0) {
			i++;
			w++;
			continue;
		}
		w += ed_utf8_width_cp(cp);
		i += n;
	}
	return w;
}

int
ed_utf8_prev(const char *s, int pos)
{
	int32_t i;
	UChar32 c;
	if (pos <= 0)
		return 0;
	i = pos;
	U8_PREV((const uint8_t *)s, 0, i, c);
	if (i < 0)
		i = 0;
	if (i >= pos)
		i = pos - 1;
	return (int)i;
}

int
ed_utf8_next(const char *s, int len, int pos)
{
	int32_t i;
	UChar32 c;
	if (pos >= len)
		return len;
	if (pos < 0)
		pos = 0;
	i = pos;
	U8_NEXT((const uint8_t *)s, i, len, c);
	if (i <= pos)
		i = pos + 1;
	if (i > len)
		i = len;
	return (int)i;
}

#define OBUFSIZE  (1024*4)
#define IBUFSIZE  (256)

#define INPUT_ACTIVE 0
#define INPUT_IDLE 1

unsigned char outbuffer[OBUFSIZE + 1];
unsigned char *outbuf = outbuffer + 1;
int obufsize = 0;

unsigned char inbuffer[IBUFSIZE + 1];
unsigned char *inbuf = inbuffer + 1;
int ibufsize = 0;
int icurrchar = 0;
unsigned char inbuffer2[21];
int ibufsize2 = 0;
int icurrchar2 = 0;

int KEY_ESC_arg;

static int i_mode = INPUT_ACTIVE;
time_t now_t, last_utmp_update;

int canProcessSIGALRM = 0;
int occurredSIGALRM = 0;
int terminal_menu_refresh_secs = 0;
int canProcessSIGUSR2 = 0;
int occurredSIGUSR2 = 0;
void (*handlerSIGALRM) (int) = NULL;

/* Terminal input modes: DECSET 1004 focus, 1000 mouse, 1006/1016 SGR encodings. */
int terminal_focus_tracked = 0;	/* 1004 confirmed (DECRQM or CSI I/O seen) */
int terminal_focused = 1;	/* keyboard focus state reported through 1004 */
time_t terminal_focus_lost_at = 0;
int terminal_sgr_pixels = 0;	/* 1016 on: pixel coords; 0: 1006 cell fallback */
int terminal_mouse_enabled = 0;
int terminal_mouse_x = 0, terminal_mouse_y = 0;
int terminal_click_row = 0, terminal_click_col = 0;	/* 0-based cell coordinates */
static int terminal_cell_px_w = 0, terminal_cell_px_h = 0;
static int terminal_window_px_w = 0, terminal_window_px_h = 0;
static int terminal_text_cols = 0, terminal_text_rows = 0;
static int terminal_input_modes_sent = 0;
static void terminal_request_pixel_metrics(void);
static int idle_timeout_override = 0;

void hit_alarm_clock(int sig);
static int telnet_machine(int ch);
static int filter_telnet(unsigned char *s, int *len);
static int igetch2(void);
static int igetch(void);
//static void top_show(char *prompt);

void
oflush()
{
	if (obufsize) {
		if (convcode) {
			char *out;
			out = gb2big(outbuf, &obufsize, 0);
#ifdef SSHBBS
			if (ssh_write(0, out, obufsize) <= 0)
#else
			if (write(0, out, obufsize) <= 0)
#endif
				abort_bbs();
#ifdef SSHBBS
		} else if (ssh_write(0, outbuf, obufsize) <= 0)
#else
		} else if (write(0, outbuf, obufsize) <= 0)
#endif
			abort_bbs();
	}
	obufsize = 0;
}

static int
idle_limit_secs(void)
{
	int limit = uinfo.ext_idle ? (IDLE_TIMEOUT * 3) : IDLE_TIMEOUT;
	if (idle_timeout_override > 0)
		limit = idle_timeout_override;
	return limit;
}

int
terminal_idle_next_secs(void)
{
	int limit = idle_limit_secs();
	if (!currentuser || USERPERM(currentuser, PERM_NOTIMEOUT))
		return 0x7fffffff;
	if (started && terminal_focus_tracked) {
		if (terminal_focused || terminal_focus_lost_at == 0)
			return limit;
		time_t now = time(0);
		int left = limit - (int) (now - terminal_focus_lost_at);
		return left > 0 ? left : 1;
	}
	return limit;
}

void
bbs_schedule_idle_alarm(void)
{
	int next = terminal_idle_next_secs();
	if (terminal_menu_refresh_secs > 0
	    && terminal_menu_refresh_secs < next)
		next = terminal_menu_refresh_secs;
	if (next < 1)
		next = 1;
	alarm(next);
}

void
hit_alarm_clock(int sig)
{
	if (!canProcessSIGALRM && sig) {
		occurredSIGALRM = 1;
		return;
	}
	if (currentuser && USERPERM(currentuser, PERM_NOTIMEOUT))
		return;
	if (started && terminal_focus_tracked) {
		time_t now = time(0);
		int limit = idle_limit_secs();
		int elapsed;
		/* Focused terminals are being read, not abandoned. */
		if (terminal_focused) {
			alarm(limit);
			return;
		}
		if (terminal_focus_lost_at == 0)
			terminal_focus_lost_at = now;
		elapsed = (int) (now - terminal_focus_lost_at);
		/* Dual test: 1004 says focus lost AND the dwell has lasted the limit. */
		if (elapsed < limit) {
			int left = limit - elapsed;
			alarm(left > 0 ? left : 1);
			return;
		}
		clear();
		prints(convcode ? "您長時間未操作，系統將斷開連接\n" : "您长时间未操作，系统将断开连接\n");
		oflush();
		kill(getpid(), SIGHUP);
		return;
	}
	if (i_mode == INPUT_IDLE) {
		clear();
		prints(convcode ? "您長時間未操作，系統將斷開連接\n" : "您长时间未操作，系统将断开连接\n");
		oflush();
		kill(getpid(), SIGHUP);
	}
	i_mode = INPUT_IDLE;
	alarm(idle_limit_secs());
}

void
bbs_idle_check_now(void)
{
	hit_alarm_clock(0);
}

void
bbs_restore_idle_alarm(void)
{
	terminal_menu_refresh_secs = 0;
	signal(SIGALRM, (void *) hit_alarm_clock);
	handlerSIGALRM = hit_alarm_clock;
	if (started && currentuser)
		bbs_schedule_idle_alarm();
}

void
init_alarm()
{
	const char *env = getenv("YTHTNG_IDLE_TIMEOUT");
	if (env) {
		int v = atoi(env);
		if (v > 0)
			idle_timeout_override = v;
	}
	i_mode = INPUT_IDLE;
	signal(SIGALRM, (void *) hit_alarm_clock);
	handlerSIGALRM = hit_alarm_clock;
	alarm(idle_limit_secs());
}

void
bbs_reset_idle_alarm(void)
{
	if (started && currentuser && !USERPERM(currentuser, PERM_NOTIMEOUT))
		bbs_schedule_idle_alarm();
}

void
ochar(c)
int c;
{
	if (obufsize > OBUFSIZE - 1) {	/* doin a oflush */
		oflush();
	}
	outbuf[obufsize++] = c;
	/* need to change IAC to IAC IAC */
	if (c == IAC) {
		if (obufsize > OBUFSIZE - 1) {	/* doin a oflush */
			oflush();
		}
		outbuf[obufsize++] = c;
	}
}

void
output(s, len)
char *s;
int len;
{
	int l, n;
	char *p0, *p1;
	p0 = s;
	l = len;
	while ((p1 = memchr(p0, IAC, l)) != NULL) {
		n = p1 - p0 + 1;
		if (obufsize + n + 1 > OBUFSIZE) {
			oflush();
		}
		memcpy(outbuf + obufsize, p0, n);
		obufsize += n;
		p0 += n;
		l -= n;
		outbuf[obufsize++] = IAC;
	}
	if (obufsize + l > OBUFSIZE) {
		oflush();
	}
	memcpy(outbuf + obufsize, p0, l);
	obufsize += l;
}

void
outputstr(s)
char *s;
{
	output(s, strlen(s));
}

int i_newfd = 0;
struct timeval i_to, *i_top = NULL;
void (*flushf) () = NULL;

void
add_io(fd, timeout)
int fd;
int timeout;
{
	i_newfd = fd;
	if (timeout) {
		i_to.tv_sec = timeout;
		i_to.tv_usec = 0;
		i_top = &i_to;
	} else
		i_top = NULL;
}

void
add_flush(flushfunc)
void (*flushfunc) ();
{
	flushf = flushfunc;
}

int
num_in_buf()
{
	return icurrchar - ibufsize;
}

char lastch;
int telnet_state = 0;
int naw_col, naw_ln, naw_changed = 0;

/* ------------------------------------------------------------------ */
/* Kitty terminal protocol support: TTYPE, Keyboard, Graphics, OSC 72 */
/* ------------------------------------------------------------------ */
int terminal_is_kitty = 0;
int terminal_kitty_keyboard = 0;
int terminal_kitty_graphics = 0;
char terminal_type[128] = "";
static char terminal_type_raw[128] = "";

static int ttype_probe_sent = 0;
static int ttype_send_sent = 0;
static int telnet_cmd = 0;
static int sb_opt = -1;
static unsigned char sb_buf[4096];
static int sb_len = 0;

static unsigned char osc_buf[70000];
static int osc_len = 0;
static int osc_state = 0;	/* 1 collecting, 2 after ESC in OSC */

static int dnd_receiving = 0;
static char dnd_req_mime[64] = "";
static int dnd_req_idx = 0;
static unsigned char *dnd_buf = NULL;
static int dnd_len = 0, dnd_cap = 0;
static char dnd_pending_image[80] = "";
static char dnd_mimes[24][64];
static int dnd_mime_count = 0;

/* Kitty File transfer over the TTY (OSC 5113) state */
static char ft_sid[80] = "";
static char ft_path[2048] = "";
static char ft_path_b64[2800] = "";
static int ft_wait_ok = 0;
static int ft_receiving = 0;
static unsigned char *ft_buf = NULL;
static int ft_len = 0, ft_cap = 0;
static int b64_encode_chunk(const unsigned char *in, int n, char *out);
static void kitty_ft_request_file(const char *path);

static void kitty_direct_write(const char *s, int n)
{
	if (n <= 0)
		return;
	oflush();
#ifdef SSHBBS
	ssh_write(0, s, n);
#else
	while (n > 0) {
		int w = write(0, s, n);
		if (w <= 0)
			break;
		s += w;
		n -= w;
	}
#endif
}

static void kitty_send_str(const char *s)
{
	kitty_direct_write(s, strlen(s));
}

void
telnet_probe_ttype(void)
{
	static const unsigned char seq[] = { IAC, DO, TELOPT_TTYPE };
	if (ttype_probe_sent)
		return;
	ttype_probe_sent = 1;
	kitty_direct_write((const char *) seq, sizeof (seq));
}

static void
kitty_enable_after_ttype(void)
{
	if (terminal_is_kitty && !terminal_kitty_keyboard) {
		terminal_kitty_keyboard = 1;
		terminal_kitty_graphics = 1;
		/* Official Kitty keyboard protocol: push flags=1 (disambiguate) */
		kitty_send_str("\033[>1u");
		/* Official OSC 72 drag-and-drop: start accepting drops */
		kitty_send_str("\033]72;t=a;image/png image/jpeg image/gif text/uri-list\033\\");
	}
}

static int
terminal_type_wants_input_modes(const char *t)
{
	if (!t || !*t)
		return 0;
	if (!strcasecmp(t, "dumb") || !strcasecmp(t, "unknown"))
		return 0;
	return !strncasecmp(t, "xterm", 5) || !strncasecmp(t, "kitty", 5)
	    || !strncasecmp(t, "alacritty", 5) || !strncasecmp(t, "wezterm", 7)
	    || !strncasecmp(t, "foot", 4) || !strncasecmp(t, "ghostty", 7)
	    || !strncasecmp(t, "contour", 7) || !strncasecmp(t, "rxvt", 4)
	    || !strncasecmp(t, "tmux", 4) || !strncasecmp(t, "screen", 6);
}

/* Enable DECSET 1004 focus tracking, mouse button/wheel reporting and SGR
 * encoding.  1016 (SGR-Pixels) overlays 1006 (SGR cell coordinates); a terminal
 * that does not know 1016 ignores it and stays on 1006.  DECRQM then tells us
 * which encoding is really active, and confirms 1004 support. */
static void
terminal_input_modes_enable(void)
{
	if (terminal_input_modes_sent)
		return;
	terminal_input_modes_sent = 1;
	terminal_mouse_enabled = 1;
	kitty_send_str("\033[?1004h\033[?1000h\033[?1006h\033[?1016h");
	kitty_send_str("\033[?1016$p\033[?1004$p");
	terminal_request_pixel_metrics();
}

static void
terminal_request_pixel_metrics(void)
{
	/* Text cell size, window pixels and text-grid size (xterm reports 4/6/8). */
	kitty_send_str("\033[16t\033[14t\033[18t");
}

void
terminal_input_modes_disable(void)
{
	if (!terminal_input_modes_sent)
		return;
	kitty_send_str("\033[?1016l\033[?1006l\033[?1000l\033[?1004l");
	terminal_input_modes_sent = 0;
	terminal_mouse_enabled = 0;
}

static void
kitty_on_terminal_type(const unsigned char *p, int len)
{
	int i;
	char tmp[128];
	while (len > 0 && (p[len - 1] == 0 || p[len - 1] == '\r'
			   || p[len - 1] == '\n'))
		len--;
	if (len <= 0)
		return;
	i = len < (int) sizeof (tmp) - 1 ? len : (int) sizeof (tmp) - 1;
	memcpy(tmp, p, i);
	tmp[i] = 0;
	strsncpy(terminal_type_raw, tmp, sizeof (terminal_type_raw));
	/* Official TERM identifier for Kitty, per kitty glossary: xterm-kitty */
	if (!strcasecmp(tmp, "xterm-kitty")) {
		terminal_is_kitty = 1;
		strcpy(terminal_type, "xterm-kitty");
		kitty_enable_after_ttype();
	} else {
		terminal_is_kitty = 0;
		terminal_kitty_keyboard = 0;
		terminal_kitty_graphics = 0;
		strsncpy(terminal_type, tmp, sizeof (terminal_type));
	}
	if (terminal_type_wants_input_modes(tmp))
		terminal_input_modes_enable();
}

static void
telnet_process_sb(void)
{
	if (sb_opt == TELOPT_TTYPE && sb_len >= 1 && sb_buf[0] == TELQUAL_IS) {
		kitty_on_terminal_type(sb_buf + 1, sb_len - 1);
	} else if (sb_opt == TELOPT_NAWS && sb_len >= 4) {
		int cols = ((int) sb_buf[0] << 8) | sb_buf[1];
		int lines = ((int) sb_buf[2] << 8) | sb_buf[3];
		if (cols > 0 && lines > 0) {
			naw_col = cols;
			naw_ln = lines;
			naw_changed = 1;
			do_naws(naw_ln, naw_col);
		}
	}
	sb_len = 0;
	sb_opt = -1;
}

/* bbsd 在 exec 之前就发了 IAC DO NAWS / DO TTYPE，可传统实现只在用户真正
 * 敲键时才读这些协商，于是首屏永远按 80x24 的编译期默认值排版：窗口再大，
 * 也只在左上角画 80 列、24 行，右下留一大片空白。登录前先做一次限时探测，
 * 把已经到达的字节收下来过一遍 filter_telnet()（里面会触发 do_naws() 重新
 * 计算 t_lines/t_columns），纯输入字节则暂存，交给 igetch() 正常消费。 */
static unsigned char early_input[IBUFSIZE];
static int early_input_len = 0;

void
telnet_sync_size(void)
{
	fd_set fds;
	struct timeval to;
	int i, n, sr;
	int was_changed = naw_changed;

	if (early_input_len || naw_changed)
		return;
	for (i = 0; i < 8; i++) {	/* 8 * 60ms = 上限 ~480ms */
		FD_ZERO(&fds);
		FD_SET(0, &fds);
		to.tv_sec = 0;
		to.tv_usec = 60000;
		sr = select(1, &fds, NULL, NULL, &to);
		if (sr <= 0)
			continue;
		n = read(0, inbuffer + 1, IBUFSIZE);
		if (n <= 0)
			continue;
		filter_telnet(inbuffer + 1, &n);
		if (n > 0) {
			int room = (int) sizeof (early_input) - early_input_len;
			if (n > room)
				n = room;
			memcpy(early_input + early_input_len, inbuffer + 1, n);
			early_input_len += n;
		}
		if (!was_changed && naw_changed)
			break;	/* 尺寸已拿到，剩下的时间不必再等 */
	}
}

static int
telnet_machine(int ch)
{
	switch (telnet_state) {
	case 255:		/* after the first IAC */
		switch (ch) {
		case DO:
		case DONT:
		case WILL:
		case WONT:
			telnet_cmd = ch;
			telnet_state = 1;
			break;
		case SB:
			telnet_state = 2;
			sb_opt = -1;
			sb_len = 0;
			break;
		case IAC:
			telnet_state = 0;
			return IAC;
		default:
			telnet_state = 0;
		}
		break;
	case 1:		/* option after DO/DONT/WILL/WONT */
		telnet_state = 0;
		if (telnet_cmd == WILL && ch == TELOPT_TTYPE) {
			if (!ttype_send_sent) {
				static const unsigned char seq[] = {
					IAC, SB, TELOPT_TTYPE,
					TELQUAL_SEND, IAC, SE
				};
				ttype_send_sent = 1;
				kitty_direct_write((const char *) seq,
						   sizeof (seq));
			}
		}
		break;
	case 2:		/* first byte of SB is option */
		sb_opt = ch;
		sb_len = 0;
		telnet_state = 3;
		break;
	case 3:		/* SB payload */
		if (ch == IAC)
			telnet_state = 4;
		else if (sb_len < (int) sizeof (sb_buf))
			sb_buf[sb_len++] = (unsigned char) ch;
		break;
	case 4:		/* IAC inside SB: SE or escaped IAC */
		if (ch == SE) {
			telnet_process_sb();
			telnet_state = 0;
		} else if (ch == IAC) {
			if (sb_len < (int) sizeof (sb_buf))
				sb_buf[sb_len++] = IAC;
			telnet_state = 3;
		} else {
			telnet_state = 3;
		}
		break;
	}
	return 0;
}

/* ---- base64 / OSC 72 drag-and-drop ---- */
static int
b64_val(int c)
{
	if (c >= 'A' && c <= 'Z')
		return c - 'A';
	if (c >= 'a' && c <= 'z')
		return c - 'a' + 26;
	if (c >= '0' && c <= '9')
		return c - '0' + 52;
	if (c == '+')
		return 62;
	if (c == '/')
		return 63;
	return -1;
}

static unsigned char *
b64_decode(const char *in, int inlen, int *outlen)
{
	unsigned char *out;
	int i, n = 0, acc = 0, bits = 0;
	out = malloc((inlen / 4 + 2) * 3 + 4);
	if (!out)
		return NULL;
	for (i = 0; i < inlen; i++) {
		int v;
		if (in[i] == '=' || in[i] == '\r' || in[i] == '\n'
		    || in[i] == ' ' || in[i] == '\t')
			continue;
		v = b64_val((unsigned char) in[i]);
		if (v < 0)
			continue;
		acc = (acc << 6) | v;
		bits += 6;
		if (bits >= 8) {
			bits -= 8;
			out[n++] = (unsigned char) ((acc >> bits) & 0xFF);
		}
	}
	*outlen = n;
	return out;
}

static void
dnd_reset_receive(void)
{
	dnd_receiving = 0;
	dnd_req_mime[0] = 0;
	dnd_req_idx = 0;
	if (dnd_buf) {
		free(dnd_buf);
		dnd_buf = NULL;
	}
	dnd_len = dnd_cap = 0;
}

static void
kitty_notify(const char *msg)
{
	char buf[256];
	snprintf(buf, sizeof (buf), "\033]9;%s\033\\", msg);
	kitty_send_str(buf);
}

static int
kitty_image_ext(const unsigned char *d, int n, char *ext, int extsz)
{
	if (n >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N'
	    && d[3] == 'G') {
		strcpy(ext, "png");
		return 0;
	}
	if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) {
		strcpy(ext, "jpg");
		return 0;
	}
	if (n >= 6 && (!memcmp(d, "GIF87a", 6) || !memcmp(d, "GIF89a", 6))) {
		strcpy(ext, "gif");
		return 0;
	}
	if (n >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) {
		strcpy(ext, "webp");
		return 0;
	}
	ext[0] = 0;
	return -1;
}

static int
kitty_save_image(const unsigned char *data, int len, char *name, int namesz)
{
	char ext[8], path[512];
	FILE *fp;
	static int seqno = 0;
	time_t now = time(NULL);
	if (len <= 0 || kitty_image_ext(data, len, ext, sizeof (ext)) < 0)
		return -1;
	mkdir(MY_BBS_HOME "/images", 0777);
	seqno++;
	snprintf(name, namesz, "img-%ld-%d-%d.%s", (long) now,
		 (int) (getpid() % 10000), seqno, ext);
	snprintf(path, sizeof (path), MY_BBS_HOME "/images/%s", name);
	fp = fopen(path, "wb");
	if (!fp)
		return -1;
	if (fwrite(data, 1, len, fp) != (size_t) len) {
		fclose(fp);
		unlink(path);
		return -1;
	}
	fclose(fp);
	return 0;
}

/* ---- Kitty File transfer over the TTY (OSC 5113) ---- */
static void
ft_reset_buf(void)
{
	if (ft_buf) {
		free(ft_buf);
		ft_buf = NULL;
	}
	ft_len = ft_cap = 0;
}

static void
ft_append(const unsigned char *d, int n)
{
	if (n <= 0)
		return;
	if (ft_len + n + 1 > ft_cap) {
		int nc = ft_cap ? ft_cap * 2 : 65536;
		unsigned char *nb;
		while (nc < ft_len + n + 1)
			nc *= 2;
		nb = realloc(ft_buf, nc);
		if (!nb)
			return;
		ft_buf = nb;
		ft_cap = nc;
	}
	memcpy(ft_buf + ft_len, d, n);
	ft_len += n;
	ft_buf[ft_len] = 0;
}

static void
kitty_ft_request_file(const char *path)
{
	char seq[3000];
	if (!terminal_is_kitty || ft_sid[0])
		return;
	if (!path || strlen(path) >= sizeof (ft_path) - 1)
		return;
	strsncpy(ft_path, path, sizeof (ft_path));
	b64_encode_chunk((const unsigned char *) path, strlen(path),
			 ft_path_b64);
	snprintf(ft_sid, sizeof (ft_sid), "bbs%d%ld", (int) (getpid() % 10000),
		 (long) (time(NULL) % 100000));
	ft_wait_ok = 1;
	ft_receiving = 0;
	ft_reset_buf();
	snprintf(seq, sizeof (seq),
		 "\033]5113;ac=receive;id=%s;sz=1\033\\", ft_sid);
	kitty_send_str(seq);
}

static void
ft_handle_status(const char *stval)
{
	char tmp[256];
	int n = 0;
	unsigned char *dec = NULL;
	int dlen = 0;
	const char *st = stval;
	if (strchr(stval, ':')) {
		/* POSIX style error detail may contain a colon */
	} else {
		dec = b64_decode(stval, strlen(stval), &dlen);
		if (dec && dlen > 0 && dlen < (int) sizeof (tmp)) {
			memcpy(tmp, dec, dlen);
			tmp[dlen] = 0;
			if (!strncmp(tmp, "OK", 2) || !strncmp(tmp, "STARTED", 7)
			    || !strncmp(tmp, "PROGRESS", 8)
			    || !strncmp(tmp, "CANCELED", 8)
			    || strchr(tmp, ':'))
				st = tmp;
		}
		if (dec)
			free(dec);
	}
	n = 0;
	if (ft_wait_ok) {
		if (!strncmp(st, "OK", 2)) {
			char seq[3000];
			ft_wait_ok = 0;
			ft_receiving = 1;
			snprintf(seq, sizeof (seq),
				 "\033]5113;ac=file;id=%s;fid=f1;n=%s\033\\",
				 ft_sid, ft_path_b64);
			kitty_send_str(seq);
		} else if (!strncmp(st, "EPERM", 5)
			   || !strncmp(st, "ENOENT", 6)
			   || !strncmp(st, "EIO", 3)) {
			ft_wait_ok = 0;
			ft_sid[0] = 0;
		}
	}
	(void) n;
}

static void
ft_handle_osc(const char *body)
{
	/* body: OSC 5113 ; key=value ; key=value ... */
	char ac[32] = "", id[96] = "", st[256] = "", d[8192];
	char fid[64] = "";
	const char *p = body;
	d[0] = 0;
	while (p && *p) {
		const char *semi = strchr(p, ';');
		int plen = semi ? (int) (semi - p) : (int) strlen(p);
		char pair[10000];
		char *eq;
		int l = plen < (int) sizeof (pair) - 1 ? plen : (int) sizeof (pair) - 1;
		memcpy(pair, p, l);
		pair[l] = 0;
		eq = strchr(pair, '=');
		if (eq) {
			char *k = pair;
			char *v = eq + 1;
			*eq = 0;
			if (!strcmp(k, "ac") || !strcmp(k, "action"))
				strsncpy(ac, v, sizeof (ac));
			else if (!strcmp(k, "id"))
				strsncpy(id, v, sizeof (id));
			else if (!strcmp(k, "st") || !strcmp(k, "status"))
				strsncpy(st, v, sizeof (st));
			else if (!strcmp(k, "d") || !strcmp(k, "data"))
				strsncpy(d, v, sizeof (d));
			else if (!strcmp(k, "fid") || !strcmp(k, "file_id"))
				strsncpy(fid, v, sizeof (fid));
		}
		p = semi ? semi + 1 : NULL;
	}
	if (!id[0] || strcmp(id, ft_sid) != 0)
		return;
	if (!strcmp(ac, "status")) {
		ft_handle_status(st);
		return;
	}
	if (!strcmp(ac, "file")) {
		ft_receiving = 1;
		return;
	}
	if (!strcmp(ac, "data") || !strcmp(ac, "end_data")) {
		int dlen = 0;
		unsigned char *dec;
		if (!d[0])
			return;
		dec = b64_decode(d, strlen(d), &dlen);
		if (dec) {
			ft_append(dec, dlen);
			free(dec);
		}
		if (!strcmp(ac, "end_data")) {
			char name[80], seq[200];
			if (ft_buf && kitty_save_image(ft_buf, ft_len, name,
						       sizeof (name)) == 0) {
				strsncpy(dnd_pending_image, name,
					 sizeof (dnd_pending_image));
				kitty_notify("已通过 Kitty 文件传输接收图片");
			}
			snprintf(seq, sizeof (seq),
				 "\033]5113;ac=finish;id=%s\033\\", ft_sid);
			kitty_send_str(seq);
			ft_receiving = 0;
			ft_wait_ok = 0;
			ft_reset_buf();
			ft_sid[0] = 0;
		}
		return;
	}
	if (!strcmp(ac, "status") || !strcmp(ac, "cancel")) {
		ft_reset_buf();
		ft_sid[0] = 0;
	}
}

static int
kitty_save_uri_list(const char *uri, int urilen)
{
	char line[2048], path[2048], *p, *q;
	int i, j;
	const char *s = uri;
	int end = urilen;
	while (end > 0 && (s[end - 1] == '\n' || s[end - 1] == '\r'
			   || s[end - 1] == 0))
		end--;
	for (i = 0; i < end; ) {
		int ll = 0;
		while (i < end && s[i] != '\n' && s[i] != '\r' && ll < 1800)
			line[ll++] = s[i++];
		while (i < end && (s[i] == '\n' || s[i] == '\r'))
			i++;
		line[ll] = 0;
		if (ll == 0 || line[0] == '#')
			continue;
		p = line;
		if (!strncmp(p, "file://", 7)) {
			p += 7;
			if (!strncmp(p, "localhost/", 10))
				p += 9;
			else if (*p != '/') {
				q = strchr(p, '/');
				if (!q)
					continue;
				p = q;
			}
		} else if (*p != '/')
			continue;
		/* percent-decode */
		for (j = 0; *p && j < (int) sizeof (path) - 1; p++) {
			if (*p == '%' && p[1] && p[2]) {
				int h1 = isdigit((unsigned char) p[1]) ?
				    p[1] - '0' : (tolower((unsigned char) p[1])
						  - 'a' + 10);
				int h2 = isdigit((unsigned char) p[2]) ?
				    p[2] - '0' : (tolower((unsigned char) p[2])
						  - 'a' + 10);
				if (h1 >= 0 && h1 < 16 && h2 >= 0 && h2 < 16) {
					path[j++] = (char) ((h1 << 4) | h2);
					p += 2;
					continue;
				}
			}
			path[j++] = *p;
		}
		path[j] = 0;
		{
			FILE *fp = fopen(path, "rb");
			unsigned char *buf;
			long sz;
			if (!fp) {
				/* Local path unavailable (remote TTY): use Kitty's
				 * OSC 5113 file transfer protocol to fetch it. */
				if (terminal_is_kitty)
					kitty_ft_request_file(path);
				continue;
			}
			fseek(fp, 0, SEEK_END);
			sz = ftell(fp);
			fseek(fp, 0, SEEK_SET);
			if (sz <= 0 || sz > 32 * 1024 * 1024) {
				fclose(fp);
				continue;
			}
			buf = malloc(sz);
			if (!buf) {
				fclose(fp);
				continue;
			}
			if (fread(buf, 1, sz, fp) == (size_t) sz) {
				char name[80];
				if (kitty_save_image(buf, (int) sz, name,
						     sizeof (name)) == 0) {
					strsncpy(dnd_pending_image, name,
						 sizeof (dnd_pending_image));
					kitty_notify("已接收拖拽图片");
				}
			}
			free(buf);
			fclose(fp);
			return 0;
		}
	}
	return -1;
}

static void
dnd_parse_mimes(const char *payload)
{
	const char *p = payload;
	dnd_mime_count = 0;
	while (*p && dnd_mime_count < 24) {
		const char *q;
		int l;
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p)
			break;
		q = p;
		while (*q && *q != ' ' && *q != '\t')
			q++;
		l = q - p;
		if (l >= (int) sizeof (dnd_mimes[0]))
			l = sizeof (dnd_mimes[0]) - 1;
		memcpy(dnd_mimes[dnd_mime_count], p, l);
		dnd_mimes[dnd_mime_count][l] = 0;
		dnd_mime_count++;
		p = q;
	}
}

static int
dnd_pick_mime(void)
{
	int i;
	const char *pref[] = { "image/png", "image/jpeg", "image/gif",
		"image/webp", NULL
	};
	for (i = 0; pref[i]; i++) {
		int k;
		for (k = 0; k < dnd_mime_count; k++)
			if (!strcasecmp(dnd_mimes[k], pref[i]))
				return k;
	}
	for (i = 0; i < dnd_mime_count; i++)
		if (!strncasecmp(dnd_mimes[i], "image/", 6))
			return i;
	for (i = 0; i < dnd_mime_count; i++)
		if (!strcasecmp(dnd_mimes[i], "text/uri-list"))
			return i;
	return -1;
}

static void
dnd_finish_receive(void)
{
	kitty_send_str("\033]72;t=r:o=1\033\\");
	if (strcasecmp(dnd_req_mime, "text/uri-list") == 0) {
		if (dnd_buf)
			kitty_save_uri_list((const char *) dnd_buf, dnd_len);
	} else if (dnd_buf) {
		char name[80];
		if (kitty_save_image(dnd_buf, dnd_len, name, sizeof (name)) == 0) {
			strsncpy(dnd_pending_image, name,
				 sizeof (dnd_pending_image));
			kitty_notify("已接收拖拽图片");
		}
	}
	dnd_reset_receive();
}

static void
dnd_append(const unsigned char *data, int len)
{
	if (len <= 0)
		return;
	if (dnd_len + len + 1 > dnd_cap) {
		int nc = dnd_cap ? dnd_cap * 2 : 65536;
		unsigned char *nb;
		while (nc < dnd_len + len + 1)
			nc *= 2;
		nb = realloc(dnd_buf, nc);
		if (!nb)
			return;
		dnd_buf = nb;
		dnd_cap = nc;
	}
	memcpy(dnd_buf + dnd_len, data, len);
	dnd_len += len;
	dnd_buf[dnd_len] = 0;
}

static void
kitty_dnd_handle_osc(const char *body)
{
	char meta[1024], *semi, *mp;
	const char *payload = "";
	char t = 0;
	int m = 0, i;
	semi = strchr(body, ';');
	if (semi) {
		int ml = semi - body;
		if (ml > (int) sizeof (meta) - 1)
			ml = sizeof (meta) - 1;
		memcpy(meta, body, ml);
		meta[ml] = 0;
		payload = semi + 1;
	} else {
		strsncpy(meta, body, sizeof (meta));
	}
	mp = meta;
	while (mp && *mp) {
		char *next = strchr(mp, ':');
		char *eq;
		if (next)
			*next++ = 0;
		eq = strchr(mp, '=');
		if (eq) {
			*eq++ = 0;
			if (!strcmp(mp, "t"))
				t = *eq;
			else if (!strcmp(mp, "m"))
				m = atoi(eq);
		}
		mp = next;
	}
	if (t == 'a' || t == 'A' || t == 0)
		return;
	if (t == 'm') {
		/* move over window: accept copy for an image/URI mime */
		dnd_parse_mimes(payload);
		i = dnd_pick_mime();
		if (i >= 0) {
			char resp[256];
			snprintf(resp, sizeof (resp),
				 "\033]72;t=m:o=1;%s\033\\", dnd_mimes[i]);
			kitty_send_str(resp);
		} else {
			kitty_send_str("\033]72;t=m:o=0;\033\\");
		}
		return;
	}
	if (t == 'M') {
		char req[128];
		dnd_parse_mimes(payload);
		i = dnd_pick_mime();
		if (i < 0)
			return;
		dnd_reset_receive();
		dnd_receiving = 1;
		dnd_req_idx = i + 1;
		strsncpy(dnd_req_mime, dnd_mimes[i], sizeof (dnd_req_mime));
		snprintf(req, sizeof (req), "\033]72;t=r:x=%d\033\\",
			 dnd_req_idx);
		kitty_send_str(req);
		return;
	}
	if (t == 'r') {
		unsigned char *dec;
		int dlen = 0;
		if (!dnd_receiving)
			return;
		dec = b64_decode(payload, strlen(payload), &dlen);
		if (dec) {
			dnd_append(dec, dlen);
			free(dec);
		}
		if (m == 0)
			dnd_finish_receive();
		return;
	}
	if (t == 'R' || t == 'E') {
		dnd_reset_receive();
		return;
	}
}

static void
osc_dispatch(void)
{
	osc_buf[osc_len] = 0;
	if (osc_len >= 3 && !memcmp(osc_buf, "72;", 3))
		kitty_dnd_handle_osc((const char *) osc_buf + 3);
	else if (osc_len >= 6 && !memcmp(osc_buf, "5113;", 5))
		ft_handle_osc((const char *) osc_buf + 5);
	osc_len = 0;
}

static void
terminal_sync_focus_state(void)
{
	uinfo.idle.focus.tracked = terminal_focus_tracked ? YEA : NA;
	uinfo.idle.focus.focused = terminal_focused ? YEA : NA;
	uinfo.idle.focus.lost_at = terminal_focus_lost_at;
	if (utmpent > 0)
		update_utmp();
}

static void
terminal_focus_event(int focused)
{
	time_t now = time(0);
	terminal_focus_tracked = 1;
	if (focused) {
		terminal_focused = 1;
		terminal_focus_lost_at = 0;
	} else {
		if (terminal_focused || terminal_focus_lost_at == 0)
			terminal_focus_lost_at = now;
		terminal_focused = 0;
	}
	uinfo.lasttime = now;
	now_t = now;
	i_mode = INPUT_ACTIVE;
	terminal_sync_focus_state();
	if (started && currentuser &&
	    !USERPERM(currentuser, PERM_NOTIMEOUT))
		bbs_schedule_idle_alarm();
}

static void
terminal_mouse_event(unsigned int cb, int x, int y)
{
	time_t now = time(0);
	terminal_mouse_x = x;
	terminal_mouse_y = y;
	uinfo.lasttime = now;
	now_t = now;
	i_mode = INPUT_ACTIVE;
	if (terminal_focus_tracked) {
		/* Focused again implies user action; keep shared state fresh. */
		if (utmpent > 0)
			update_utmp();
	}
	(void) cb;
}

static void
terminal_decrqm_response(int mode, int status)
{
	int supported = (status >= 1 && status <= 4);
	if (mode == 1016) {
		terminal_sgr_pixels = supported ? 1 : 0;
		if (!supported)	/* pixel mode unsupported: stay on 1006 */
			kitty_send_str("\033[?1006h");
	} else if (mode == 1004) {
		terminal_focus_tracked = supported ? 1 : 0;
		if (!supported) {
			terminal_focused = 1;
			terminal_focus_lost_at = 0;
		}
		terminal_sync_focus_state();
	}
}

/* Returns 0: pass through unchanged; 1: consumed; 2: wheel-up key; 3: wheel-down key. */
static int
terminal_csi_dispatch(const unsigned char *buf, int len)
{
	int i, vi, vals[3];
	unsigned int v;
	if (len == 3 && (buf[2] == 'I' || buf[2] == 'O')) {
		terminal_focus_event(buf[2] == 'I');
		return 1;
	}
	if (len >= 6 && buf[2] == '<' && (buf[len - 1] == 'M' || buf[len - 1] == 'm')) {
		memset(vals, 0, sizeof (vals));
		vi = 0;
		v = 0;
		for (i = 3; i < len - 1; i++) {
			if (buf[i] >= '0' && buf[i] <= '9') {
				v = v * 10 + (buf[i] - '0');
				if (v > 1000000)
					v = 1000000;
			} else if (buf[i] == ';') {
				if (vi < 3)
					vals[vi++] = (int) v;
				v = 0;
			} else {
				return 1;	/* malformed mouse report: eat it */
			}
		}
		if (vi < 3)
			vals[vi++] = (int) v;
		if (vi == 3) {
			terminal_mouse_event((unsigned int) vals[0], vals[1], vals[2]);
			if (buf[len - 1] == 'M' && (vals[0] & 64)
			    && !(vals[0] & 32)) {
				int b = vals[0] & 3;
				if (b == 0)
					return 2;	/* wheel up -> KEY_UP */
				if (b == 1)
					return 3;	/* wheel down -> KEY_DOWN */
			}
			/* Left button press: turn the report into a click in cell coordinates. */
			if (buf[len - 1] == 'M' && !(vals[0] & 64)
			    && !(vals[0] & 132) && (vals[0] & 3) == 0) {
				int row = 0, col = 0, cw = 0, chh = 0;
				if (terminal_sgr_pixels) {
					cw = terminal_cell_px_w;
					chh = terminal_cell_px_h;
					if (cw <= 0 && terminal_window_px_w > 0
					    && terminal_text_cols > 0)
						cw = terminal_window_px_w / terminal_text_cols;
					if (chh <= 0 && terminal_window_px_h > 0
					    && terminal_text_rows > 0)
						chh = terminal_window_px_h / terminal_text_rows;
					if (cw <= 0 || chh <= 0) {
						terminal_request_pixel_metrics();
						return 1;
					}
					col = (vals[1] > 0 ? vals[1] - 1 : 0) / cw;
					row = (vals[2] > 0 ? vals[2] - 1 : 0) / chh;
				} else {
					col = vals[1] - 1;
					row = vals[2] - 1;
				}
				if (row < 0)
					row = 0;
				if (col < 0)
					col = 0;
				if (t_lines > 0 && row >= t_lines)
					row = t_lines - 1;
				if (t_columns > 0 && col >= t_columns)
					col = t_columns - 1;
				terminal_click_row = row;
				terminal_click_col = col;
				return 4;
			}
		}
		return 1;
	}
	if (len >= 5 && buf[len - 1] == 't'
	    && buf[2] >= '0' && buf[2] <= '9') {
		int code = 0, a = 0, b = 0, vi2 = 0;
		v = 0;
		for (i = 2; i < len - 1; i++) {
			if (buf[i] >= '0' && buf[i] <= '9') {
				v = v * 10 + (buf[i] - '0');
			} else if (buf[i] == ';') {
				if (vi2 == 0)
					code = (int) v;
				else if (vi2 == 1)
					a = (int) v;
				v = 0;
				vi2++;
			} else {
				break;
			}
		}
		b = (int) v;
		if (code == 4) {
			terminal_window_px_h = a;
			terminal_window_px_w = b;
		} else if (code == 6) {
			terminal_cell_px_h = a;
			terminal_cell_px_w = b;
		} else if (code == 8) {
			terminal_text_rows = a;
			terminal_text_cols = b;
		}
		return 1;
	}
	if (len >= 5 && buf[2] == '?' && buf[len - 2] == '$' && buf[len - 1] == 'y') {
		int mode = 0, status = 0;
		i = 3;
		while (i < len - 2 && buf[i] >= '0' && buf[i] <= '9')
			mode = mode * 10 + (buf[i++] - '0');
		if (i < len - 2 && buf[i] == ';') {
			i++;
			while (i < len - 2 && buf[i] >= '0' && buf[i] <= '9')
				status = status * 10 + (buf[i++] - '0');
		}
		if (mode > 0)
			terminal_decrqm_response(mode, status);
		return 1;
	}
	return 0;
}

static unsigned char term_csi[128];
static int term_csi_len = 0;
static int term_csi_active = 0;

static int
filter_telnet(unsigned char *s, int *len)
{
	unsigned char *p1, *p2, *pend;
	int newlen = 0;
	for (p1 = s, p2 = s, pend = s + (*len); p1 != pend; p1++) {
		if (telnet_state) {
			int ch = telnet_machine(*p1);
			if (ch == IAC) {
				*p2++ = IAC;
				newlen++;
			}
			continue;
		}
		if (term_csi_active) {
			if (term_csi_len < (int) sizeof (term_csi))
				term_csi[term_csi_len++] = *p1;
			if (*p1 >= 0x40 && *p1 <= 0x7e) {
				int act = terminal_csi_dispatch(term_csi,
							       term_csi_len);
				if (act == 0) {
					memcpy(p2, term_csi, term_csi_len);
					p2 += term_csi_len;
					newlen += term_csi_len;
				} else if (act == 4) {
					char kb[32];
					int kn = snprintf(kb, sizeof (kb), "\033[9;%d;%d~",
						terminal_click_row, terminal_click_col);
					if (kn > 0 && p2 + kn <= p1 + 1) {
						memcpy(p2, kb, kn);
						p2 += kn;
						newlen += kn;
					}
				} else if (act >= 2) {
					*p2++ = 0x1b;
					*p2++ = '[';
					*p2++ = (act == 2) ? 'A' : 'B';
					newlen += 3;
				}
				term_csi_active = 0;
				term_csi_len = 0;
			}
			continue;
		}
		if (osc_state == 1) {
			if (*p1 == 0x07) {
				osc_dispatch();
				osc_state = 0;
			} else if (*p1 == 0x1b) {
				osc_state = 2;
			} else if (osc_len < (int) sizeof (osc_buf) - 1) {
				osc_buf[osc_len++] = *p1;
			}
			continue;
		}
		if (osc_state == 2) {
			if (*p1 == '\\') {
				osc_dispatch();
				osc_state = 0;
			} else {
				if (osc_len < (int) sizeof (osc_buf) - 2)
					osc_buf[osc_len++] = 0x1b;
				if (*p1 != 0x1b && osc_len < (int) sizeof (osc_buf) - 1)
					osc_buf[osc_len++] = *p1;
				osc_state = 1;
			}
			continue;
		}
		if (*p1 == IAC) {
			telnet_state = 255;
			continue;
		}
		if (*p1 == 0x1b && p1 + 1 < pend && p1[1] == ']') {
			osc_state = 1;
			osc_len = 0;
			p1++;
			continue;
		}
		if (*p1 == 0x1b && p1 + 1 < pend && p1[1] == '[') {
			term_csi[0] = 0x1b;
			term_csi[1] = '[';
			term_csi_len = 2;
			term_csi_active = 1;
			p1++;
			continue;
		}
		*p2++ = *p1;
		newlen++;
	}
	return (*len = newlen);
}

int
kitty_has_dropped_image(void)
{
	return dnd_pending_image[0] != 0;
}

int
kitty_take_dropped_image(char *out, int outsize)
{
	if (!dnd_pending_image[0])
		return 0;
	strsncpy(out, dnd_pending_image, outsize);
	dnd_pending_image[0] = 0;
	return 1;
}

static int
b64_encode_chunk(const unsigned char *in, int n, char *out)
{
	static const char tbl[] =
	    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	int i, o = 0;
	for (i = 0; i < n; i += 3) {
		unsigned int v = in[i] << 16;
		if (i + 1 < n)
			v |= in[i + 1] << 8;
		if (i + 2 < n)
			v |= in[i + 2];
		out[o++] = tbl[(v >> 18) & 63];
		out[o++] = tbl[(v >> 12) & 63];
		out[o++] = (i + 1 < n) ? tbl[(v >> 6) & 63] : '=';
		out[o++] = (i + 2 < n) ? tbl[v & 63] : '=';
	}
	out[o] = 0;
	return o;
}

/* Unicode placeholders for inline images (Kitty graphics protocol):
 * U+10EEEE + row/column diacritics, virtual placement U=1. */
int kitty_inline_avail_rows = 24;

static const unsigned short kitty_rowcol_diacritics[] = {
	0x0305, 0x030D, 0x030E, 0x0310, 0x0312, 0x033D, 0x033E, 0x033F,
	0x0346, 0x034A, 0x034B, 0x034C, 0x0350, 0x0351, 0x0352, 0x0357,
	0x035B, 0x0363, 0x0364, 0x0365, 0x0366, 0x0367, 0x0368, 0x0369,
	0x036A, 0x036B, 0x036C, 0x036D, 0x036E, 0x036F, 0x0483, 0x0484,
	0x0485, 0x0486, 0x0487, 0x0592, 0x0593, 0x0594, 0x0595, 0x0597,
	0x0598, 0x0599, 0x059C, 0x059D, 0x059E, 0x059F, 0x05A0, 0x05A1,
	0x05A8, 0x05A9, 0x05AB, 0x05AC, 0x05AF, 0x05C4, 0x0610, 0x0611,
	0x0612, 0x0613, 0x0614, 0x0615, 0x0616, 0x0617, 0x0657, 0x0658,
	0x0659, 0x065A, 0x065B, 0x065D, 0x065E, 0x06D6, 0x06D7, 0x06D8,
	0x06D9, 0x06DA, 0x06DB, 0x06DC, 0x06DF, 0x06E0, 0x06E1, 0x06E2,
	0x06E4, 0x06E7, 0x06E8, 0x06EB, 0x06EC, 0x0730, 0x0732, 0x0733,
	0x0735, 0x0736, 0x073A, 0x073D, 0x073F, 0x0740, 0x0741, 0x0743,
	0x0745, 0x0747, 0x0749, 0x074A, 0x07EB, 0x07EC, 0x07ED, 0x07EE,
	0x07EF, 0x07F0, 0x07F1, 0x07F3, 0x0816, 0x0817, 0x0818, 0x0819,
	0x081B, 0x081C, 0x081D, 0x081E, 0x081F, 0x0820, 0x0821, 0x0822,
	0x0823, 0x0825, 0x0826, 0x0827, 0x0829, 0x082A, 0x082B, 0x082C,
};

static void
kitty_utf8_put(char *out, int *o, unsigned int cp)
{
	if (cp < 0x80) {
		out[(*o)++] = (char) cp;
	} else if (cp < 0x800) {
		out[(*o)++] = (char) (0xC0 | (cp >> 6));
		out[(*o)++] = (char) (0x80 | (cp & 0x3F));
	} else if (cp < 0x10000) {
		out[(*o)++] = (char) (0xE0 | (cp >> 12));
		out[(*o)++] = (char) (0x80 | ((cp >> 6) & 0x3F));
		out[(*o)++] = (char) (0x80 | (cp & 0x3F));
	} else {
		out[(*o)++] = (char) (0xF0 | (cp >> 18));
		out[(*o)++] = (char) (0x80 | ((cp >> 12) & 0x3F));
		out[(*o)++] = (char) (0x80 | ((cp >> 6) & 0x3F));
		out[(*o)++] = (char) (0x80 | (cp & 0x3F));
	}
}

static unsigned int
kitty_inline_image_id(const char *name)
{
	unsigned int h = 2166136261u;
	const unsigned char *p = (const unsigned char *) name;
	while (*p) {
		h ^= *p++;
		h *= 16777619u;
	}
	h &= 0xFFFFFFu;
	if (h == 0)
		h = 1;
	return h;
}

/* Returns 1 and sets cols/rows for a PNG; fallback dimensions otherwise. */
static int
kitty_inline_metrics(const char *name, const char *path, int maxcols,
		     int *cols, int *rows, unsigned int *id)
{
	FILE *fp;
	unsigned char hdr[26];
	int iw = 0, ih = 0;
	int c, r;
	if (!terminal_is_kitty || maxcols < 8)
		return 0;
	if (maxcols > 80)
		maxcols = 80;
	fp = fopen(path, "rb");
	if (fp) {
		if (fread(hdr, 1, sizeof (hdr), fp) == sizeof (hdr) &&
		    hdr[0] == 0x89 && hdr[1] == 'P' && hdr[2] == 'N' &&
		    hdr[3] == 'G') {
			iw = (hdr[16] << 24) | (hdr[17] << 16) |
			    (hdr[18] << 8) | hdr[19];
			ih = (hdr[20] << 24) | (hdr[21] << 16) |
			    (hdr[22] << 8) | hdr[23];
		}
		fclose(fp);
	}
	if (iw <= 0 || ih <= 0) {
		iw = 760;
		ih = 440;
	}
	c = maxcols;
	/* Cell is roughly twice as tall as wide. */
	r = (c * ih + 2 * iw - 1) / (2 * iw);
	if (r < 4)
		r = 4;
	if (r > 24)
		r = 24;
	if (kitty_inline_avail_rows < 4)
		return 0;
	if (r > kitty_inline_avail_rows) {
		r = kitty_inline_avail_rows;
		c = (int)(((long) r * 2 * iw) / ih);
		if (c > maxcols)
			c = maxcols;
		if (c < 8)
			return 0;
		r = (c * ih + 2 * iw - 1) / (2 * iw);
		if (r > kitty_inline_avail_rows)
			r = kitty_inline_avail_rows;
		if (r < 1)
			return 0;
	}
	*cols = c;
	*rows = r;
	*id = kitty_inline_image_id(name);
	return 1;
}

int
kitty_inline_image_rows(const char *name, const char *path, int maxcols)
{
	int cols, rows;
	unsigned int id;
	if (!kitty_inline_metrics(name, path, maxcols, &cols, &rows, &id))
		return 1;
	return rows;
}

/* Transmit the image as a virtual placement (U=1, C=1, q=2) and then print
 * rows x cols Unicode placeholder cells.  Returns number of rows printed. */
int
kitty_print_inline_image(const char *name, const char *path, int maxcols)
{
	FILE *fp;
	long size, off = 0;
	int cols, rows, r, c, first = 1, o;
	unsigned int id;
	unsigned char in[3072];
	char b64[4200], hdr[192], frame[4500];
	char *line;
	int cap;
	if (!kitty_inline_metrics(name, path, maxcols, &cols, &rows, &id))
		return 0;
	fp = fopen(path, "rb");
	if (!fp)
		return 0;
	fseek(fp, 0, SEEK_END);
	size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	if (size <= 0) {
		fclose(fp);
		return 0;
	}
	for (off = 0; off < size; ) {
		int n = fread(in, 1, sizeof (in), fp);
		int last, bl, hl, fl;
		if (n <= 0)
			break;
		off += n;
		last = (off >= size);
		bl = b64_encode_chunk(in, n, b64);
		if (first) {
			hl = snprintf(hdr, sizeof (hdr),
				      "a=T,f=100,t=d,q=2,U=1,C=1,c=%d,r=%d,i=%u,m=%d;",
				      cols, rows, id, last ? 0 : 1);
			first = 0;
		} else {
			hl = snprintf(hdr, sizeof (hdr), "m=%d;", last ? 0 : 1);
		}
		if (hl < 0)
			hl = 0;
		if (hl > (int) sizeof (hdr))
			hl = sizeof (hdr);
		fl = 0;
		frame[fl++] = 0x1b;
		frame[fl++] = '_';
		frame[fl++] = 'G';
		if (fl + hl + bl + 2 > (int) sizeof (frame))
			hl = (int) sizeof (frame) - bl - 2 - fl;
		if (hl < 0)
			hl = 0;
		memcpy(frame + fl, hdr, hl);
		fl += hl;
		memcpy(frame + fl, b64, bl);
		fl += bl;
		frame[fl++] = 0x1b;
		frame[fl++] = '\\';
		kitty_direct_write(frame, fl);
	}
	fclose(fp);
	cap = cols * 16 + 64;
	line = (char *) malloc(cap);
	if (!line)
		return 0;
	for (r = 0; r < rows; r++) {
		o = 0;
		o += snprintf(line + o, cap - o, "\033[38;2;%u;%u;%um",
			      (id >> 16) & 0xFF, (id >> 8) & 0xFF, id & 0xFF);
		for (c = 0; c < cols; c++) {
			/* U+10EEEE placeholder */
			line[o++] = (char) 0xF4;
			line[o++] = (char) 0x8E;
			line[o++] = (char) 0xBB;
			line[o++] = (char) 0xAE;
			kitty_utf8_put(line, &o,
				       kitty_rowcol_diacritics[r & 127]);
			kitty_utf8_put(line, &o,
				       kitty_rowcol_diacritics[c & 127]);
		}
		line[o++] = 0x1b;
		line[o++] = '[';
		line[o++] = '3';
		line[o++] = '9';
		line[o++] = 'm';
		line[o++] = '\r';
		line[o++] = '\n';
		kitty_direct_write(line, o);
	}
	free(line);
	return rows;
}

/* Send a PNG/JPEG/GIF file directly with the Kitty Graphics protocol
 * (f=100, t=d, base64 chunks <= 4096 bytes, a=T transmit-and-display). */
void
kitty_show_image_file(const char *path, int cols)
{
	FILE *fp;
	long size;
	unsigned char in[3072];
	char b64[4200], hdr[192], frame[4500];
	unsigned int id;
	int first = 1;
	long off = 0;
	fp = fopen(path, "rb");
	if (!fp)
		return;
	fseek(fp, 0, SEEK_END);
	size = ftell(fp);
	fseek(fp, 0, SEEK_SET);
	if (size <= 0) {
		fclose(fp);
		return;
	}
	id = (unsigned int) (getpid() % 100000 + 1);
	for (off = 0; off < size; ) {
		int n = fread(in, 1, sizeof (in), fp);
		int last, bl, hl, fl;
		if (n <= 0)
			break;
		off += n;
		last = (off >= size);
		bl = b64_encode_chunk(in, n, b64);
		if (first) {
			hl = snprintf(hdr, sizeof (hdr),
				      "a=T,f=100,t=d,q=2,c=%d,i=%u,m=%d;",
				      cols > 0 ? cols : 60, id, last ? 0 : 1);
			first = 0;
		} else {
			hl = snprintf(hdr, sizeof (hdr), "m=%d;",
				      last ? 0 : 1);
		}
		if (hl < 0)
			hl = 0;
		if (hl > (int) sizeof (hdr))
			hl = sizeof (hdr);
		fl = 0;
		frame[fl++] = 0x1b;
		frame[fl++] = '_';
		frame[fl++] = 'G';
		if (fl + hl + bl + 2 > (int) sizeof (frame))
			hl = (int) sizeof (frame) - bl - 2 - fl;
		if (hl < 0)
			hl = 0;
		memcpy(frame + fl, hdr, hl);
		fl += hl;
		memcpy(frame + fl, b64, bl);
		fl += bl;
		frame[fl++] = 0x1b;
		frame[fl++] = '\\';
		kitty_direct_write(frame, fl);
	}
	fclose(fp);
}

void
kitty_clear_images(void)
{
	static const char seq[] = "\033_Ga=d,d=A\033\\";
	if (terminal_is_kitty)
		kitty_direct_write((char *) seq, sizeof (seq) - 1);
}

static int
igetch2()
{
	unsigned char c;

      igetagain2:
	while ((icurrchar2 < ibufsize2) && (inbuf[icurrchar2] == 0))
		icurrchar2++;

	if (ibufsize2 <= icurrchar2) {
		fd_set readfds;
		struct timeval to;
		int sr, hifd;
		if (i_top)
			to = *i_top;
		else {
			to.tv_sec = IDLE_TIMEOUT * 60 * 3;
			to.tv_usec = 0;;
		}
		hifd = 1;
		FD_ZERO(&readfds);

		while (1) {
			switchSIGALRM(1);
			switchSIGUSR2(1);
			FD_SET(0, &readfds);
#ifdef SSHBBS
			sr = ssh_select(hifd, &readfds, NULL, NULL, &to);
#else
			sr = select(hifd, &readfds, NULL, NULL, &to);
#endif
			switchSIGALRM(0);
			switchSIGUSR2(0);
			if (sr >= 0)
				break;
			if (errno == EINTR)
				continue;
			else
				abort_bbs();
		}
		if ((sr == 0) && (!i_top))
			abort_bbs();
		if (sr == 0)
			return I_TIMEOUT;
		now_t = time(0);
		uinfo.lasttime = now_t;
		if ((unsigned long) now_t - (unsigned long) last_utmp_update > 60) {
			update_utmp();
		}
#ifdef SSHBBS
		while ((ibufsize2 = ssh_read(0, inbuffer2 + 1, 20)) <= 0) {
#else
		while ((ibufsize2 = read(0, inbuffer2 + 1, 20)) <= 0) {
#endif
			if (ibufsize2 == 0)
				longjmp(byebye, -1);
			if (ibufsize2 < 0 && errno != EINTR)
				longjmp(byebye, -1);
		}
		if (!filter_telnet(inbuffer2 + 1, &ibufsize2)) {
			icurrchar2 = 0;
			ibufsize2 = 0;
			goto igetagain2;
		}
		/* UTF-8 简体/繁體 mode conversion */
		if (convcode) {
			inbuf = big2gb(inbuffer2 + 1, &ibufsize2, 0);
			if (ibufsize2 == 0) {
				icurrchar2 = 0;
				goto igetagain2;
			}
		} else
			inbuf = inbuffer2 + 1;
		/* end */
		icurrchar2 = 0;
	}

	if (icurrchar2 >= ibufsize2)
		goto igetagain2;

	if (((inbuf[icurrchar2] == '\n') && (lastch == '\r'))
	    || ((inbuf[icurrchar2] == '\r') && (lastch == '\n'))) {
		lastch = 0;
		icurrchar2++;
		goto igetagain2;
	}
	lastch = inbuf[icurrchar2];

	i_mode = INPUT_ACTIVE;
	c = inbuf[icurrchar2];
	switch (c) {
	case Ctrl('L'):
		redoscr();
		icurrchar2++;
		goto igetagain2;
	default:
		break;
	}
	icurrchar2++;
	while ((icurrchar2 != ibufsize2) && (inbuf[icurrchar2] == 0))
		icurrchar2++;
	return c;
}

static int
igetch()
{
	unsigned char c;
	extern int RMSG;

	if (RMSG == YEA && ((uinfo.mode == CHAT1) || (uinfo.mode == CHAT2)
			    || (uinfo.mode == CHAT3)
			    || (uinfo.mode == TALK) || (uinfo.mode == PAGE)))
		return igetch2();

      igetagain:
	if (ibufsize <= icurrchar && early_input_len > 0) {
		memcpy(inbuffer + 1, early_input, early_input_len);
		ibufsize = early_input_len;
		icurrchar = 0;
		early_input_len = 0;
		inbuf = inbuffer + 1;
	}
	while ((icurrchar < ibufsize) && (inbuf[icurrchar] == 0))
		icurrchar++;
	if (ibufsize <= icurrchar) {
		fd_set readfds;
		struct timeval to;
		int sr, hifd = 1;

		if (flushf && RMSG == NA)
			(*flushf) ();
		refresh();
		hifd = 1;
		if (i_newfd && RMSG == NA) {
			hifd = i_newfd + 1;
		}
		if (i_top && RMSG == NA)
			to = *i_top;
		else {
			to.tv_sec = IDLE_TIMEOUT * 60 * 3;
			to.tv_usec = 0;
		}
		FD_ZERO(&readfds);

		while (1) {
			switchSIGALRM(1);
			switchSIGUSR2(1);
			FD_SET(0, &readfds);
			if (i_newfd) {
				FD_SET(i_newfd, &readfds);
			}
#ifdef SSHBBS
			sr = ssh_select(hifd, &readfds, NULL, NULL, &to);
#else
			sr = select(hifd, &readfds, NULL, NULL, &to);
#endif
			switchSIGALRM(0);
			switchSIGUSR2(0);
			if (sr >= 0)
				break;
			if (errno == EINTR)
				continue;
			else
				abort_bbs();
		}
		if ((sr == 0) && (!i_top))
			abort_bbs();
		if (sr == 0)
			return I_TIMEOUT;
		if (i_newfd && FD_ISSET(i_newfd, &readfds))
			return I_OTHERDATA;
		now_t = time(0);
		uinfo.lasttime = now_t;
		if ((unsigned long) now_t - (unsigned long) last_utmp_update > 60) {
			update_utmp();
		}
#ifdef SSHBBS
		while ((ibufsize = ssh_read(0, inbuffer + 1, IBUFSIZE)) <= 0) {
#else
		while ((ibufsize = read(0, inbuffer + 1, IBUFSIZE)) <= 0) {
#endif
			if (ibufsize == 0)
				longjmp(byebye, -1);
			if (ibufsize < 0 && errno != EINTR)
				longjmp(byebye, -1);
		}
		if (!filter_telnet(inbuffer + 1, &ibufsize)) {
			icurrchar = 0;
			ibufsize = 0;
			goto igetagain;
		}
		/* UTF-8 简体/繁體 mode conversion */
		if (!convcode) {
			inbuf = inbuffer + 1;
		} else {
			inbuf = big2gb(inbuffer + 1, &ibufsize, 0);
			if (ibufsize == 0) {
				icurrchar = 0;
				goto igetagain;
			}
		}
		/* end */
		icurrchar = 0;
	}

	if (icurrchar >= ibufsize)
		goto igetagain;

	if (((inbuf[icurrchar] == '\n') && (lastch == '\r'))
	    || ((inbuf[icurrchar] == '\r') && (lastch == '\n'))) {
		lastch = 0;
		icurrchar++;
		goto igetagain;
	}

	lastch = inbuf[icurrchar];

	i_mode = INPUT_ACTIVE;
	c = inbuf[icurrchar];
	switch (c) {
	case Ctrl('L'):
		redoscr();
		icurrchar++;
		goto igetagain;
	default:
		break;
	}
	icurrchar++;
	while ((icurrchar != ibufsize) && (inbuf[icurrchar] == 0))
		icurrchar++;
	return c;
}

/* Decode a Kitty keyboard protocol CSI ... u sequence (flags=1):
 * CSI unicode-key-code[:alternate] ; modifiers[:event-type] [; text] u
 * Modifiers are encoded as 1 + bitmask (shift=1, alt=2, ctrl=4, ...). */
static int
kitty_decode_csi_u(const char *params)
{
	int key = 0, mods = 1, i = 0, actual;
	if (params[0] == '?')
		return 0;	/* query response, not a key event */
	if (!isdigit((unsigned char) params[i]))
		return 0;
	while (isdigit((unsigned char) params[i])) {
		key = key * 10 + (params[i] - '0');
		i++;
	}
	while (params[i] && params[i] != ';' && params[i] != ':')
		i++;
	if (params[i] == ';') {
		i++;
		mods = 0;
		while (isdigit((unsigned char) params[i])) {
			mods = mods * 10 + (params[i] - '0');
			i++;
		}
		if (mods <= 0)
			mods = 1;
	}
	actual = mods - 1;
	if (key == 27 && actual == 0) {
		KEY_ESC_arg = KEY_ESC;
		return KEY_ESC;
	}
	if (actual & 4) {	/* ctrl + key => legacy control byte */
		if (key >= 'a' && key <= 'z')
			return key & 037;
		if (key >= 'A' && key <= 'Z')
			return (key + 32) & 037;
		if (key == '[' || key == '\\' || key == ']' || key == '^'
		    || key == '_' || key == '@')
			return key & 037;
		if (key == ' ')
			return 0;
	}
	if (actual & 2)		/* alt+key: drop alt modifier rather than hang */
		return (key >= 32 && key < 127) ? key : 0;
	if (key == 13 || key == 10)
		return '\r';
	if (key == 9)
		return '\t';
	if (key == 127 || key == 8)
		return 127;
	if (key >= 32 && key < 127)
		return key;
	return 0;
}

static int
csi_first_num(const char *s)
{
	int n = 0;
	while (*s >= '0' && *s <= '9') {
		n = n * 10 + (*s - '0');
		s++;
	}
	return n;
}

int
igetkey()
{
	int mode;
	int ch, last;
	int oldblock;
	char csi[64];
	int csi_len = 0;
	extern int msg_blocked;
	sigset_t set, oldset;
	mode = last = 0;
	while (1) {
		ch = igetch();
		if ((ch == Ctrl('Z')) && (RMSG == NA)
		    && (uinfo.mode != LOCKSCREEN)) {
			if (have_msg_unread) {
				oldblock = msg_blocked;
				msg_blocked = 0;
				sigemptyset(&set);
				sigaddset(&set, SIGUSR2);
				sigprocmask(SIG_BLOCK, &set, &oldset);
				r_msg(0);
				sigprocmask(SIG_SETMASK, &oldset, NULL);
				msg_blocked = oldblock;
			} else
				r_msg2();
			return 0;
		}
		if (mode == 0) {
			if (ch == KEY_ESC)
				mode = 1;
			else
				return ch;	/* Normal Key */
		} else if (mode == 1) {	/* Escape sequence */
			if (ch == '[' || ch == 'O')
				mode = 2;
			else if (ch == '1' || ch == '4')
				mode = 3;
			else {
				KEY_ESC_arg = ch;
				return KEY_ESC;
			}
		} else if (mode == 2) {	/* Cursor key / CSI parameters */
			if (ch >= 'A' && ch <= 'D')
				return KEY_UP + (ch - 'A');
			else if ((ch >= '0' && ch <= '9') || ch == '?'
				 || ch == '>' || ch == '<' || ch == '='
				 || ch == ';' || ch == ':') {
				if (csi_len < (int) sizeof (csi) - 1) {
					csi_len = 0;
					csi[csi_len++] = (char) ch;
					mode = 4;
				}
			} else if (ch >= '1' && ch <= '6')
				mode = 3;
			else
				return ch;
		} else if (mode == 4) {	/* Full CSI sequence */
			if (ch >= 0x40 && ch <= 0x7e) {
				csi[csi_len] = 0;
				if (ch == 'u') {
					int k = kitty_decode_csi_u(csi);
					if (k)
						return k;
					mode = 0;
					last = ch;
					continue;
				}
				if (ch >= 'A' && ch <= 'D'
				    && csi_first_num(csi) == 1)
					return KEY_UP + (ch - 'A');
				if (ch == '~') {
					int n = csi_first_num(csi);
					if (n == 9) {
						char *q1 = strchr(csi, ';');
						char *q2 = q1 ? strchr(q1 + 1, ';') : NULL;
						if (q1 && q2) {
							terminal_click_row = atoi(q1 + 1);
							terminal_click_col = atoi(q2 + 1);
							return KEY_MOUSE;
						}
					}
					if (n >= 1 && n <= 6)
						return KEY_HOME + (n - 1);
				}
				/* unknown/unsupported CSI: ignore it */
				mode = 0;
				last = ch;
				continue;
			} else if (csi_len < (int) sizeof (csi) - 1) {
				csi[csi_len++] = (char) ch;
			}
		} else if (mode == 3) {	/* Ins Del Home End PgUp PgDn */
			if (ch == '~')
				return KEY_HOME + (last - '1');
			else
				return ch;
		}
		last = ch;
	}
}

int
ed_read_utf8_seq(int first, char *out)
{
	int need, i, c, n;
	unsigned int cp;
	need = ed_utf8_expected((unsigned char)first);
	if (need <= 1)
		return -1;
	out[0] = (char)first;
	for (i = 1; i < need; i++) {
		c = igetkey();
		if (c < 0 || c > 255 || (c & 0xC0) != 0x80)
			return -1;
		out[i] = (char)c;
	}
	n = ed_utf8_decode(out, need, &cp);
	return (n == need) ? need : -1;
}

char
askone(line, col, prompt, menu, dft)
int line, col;
char *prompt, *menu;
char dft;
{
	char ans, ch;

	move(line, col);
	if (prompt) {
		prints("%s", prompt);
	}
	getyx(&line, &col);
      AGAIN:ans = '\0';
	while ((ch = igetkey()) != '\r') {
		if (ch == '\n')
			break;
		if (!isprint2(ch)) {
			ans = ' ';
			outc(' ');
			move(line, col);
			continue;
		}
		outc(ch);
		move(line, col);
		ans = ch;
	}
	ans = toupper(ans);
	if (!ans || !strchr(menu, ans)) {
		if (!dft)
			goto AGAIN;
		return dft;
	}
	return ans;
}

int
getdata(line, col, prompt, buf, len, echo, clearlabel)
int line, col, len, echo, clearlabel;
char *prompt, *buf;
{
	int ch, clen = 0, curr = 0, x, y, slen;
	char seq[8];
	extern int scr_cols;
	extern int RMSG;
	extern int have_msg_unread;
	extern int k_getdata_val;

	if (len <= 0)
		return 0;
	if (clearlabel == YEA)
		buf[0] = 0;
	move(line, col);
	if (prompt)
		prints("%s", prompt);
	getyx(&y, &x);
	clen = strlen(buf);
	if (clen > len - 1)
		clen = len - 1;
	curr = clen;
	buf[clen] = '\0';
	if (echo != NA)
		prints("%s", buf);
	while (1) {
		ch = igetkey();
		if (RMSG == YEA && have_msg_unread == 0) {
			if (ch == Ctrl('Z') || ch == KEY_UP) {
				buf[0] = Ctrl('Z');
				buf[1] = '\0';
				clen = 1;
				break;
			}
			if (ch == Ctrl('A') || ch == KEY_DOWN) {
				buf[0] = Ctrl('A');
				buf[1] = '\0';
				clen = 1;
				break;
			}
		}
		if (echo == NA) {
			if (ch == '\n' || ch == '\r')
				break;
			if (ch == '\177' || ch == Ctrl('H')) {
				int p;
				if (curr == 0)
					continue;
				p = ed_utf8_prev(buf, curr);
				memmove(buf + p, buf + curr, clen - curr);
				clen -= curr - p;
				curr = p;
				buf[clen] = '\0';
				continue;
			}
			if (ch >= 0x80 && ch <= 0xFF) {
				slen = ed_read_utf8_seq(ch, seq);
				if (slen <= 0)
					continue;
			} else if (isprint2(ch)) {
				seq[0] = (char)ch;
				slen = 1;
			} else
				continue;
			if (curr + slen >= len)
				continue;
			memmove(buf + curr + slen, buf + curr, clen - curr + 1);
			memcpy(buf + curr, seq, slen);
			clen += slen;
			curr = clen;
			continue;
		}
		if (uinfo.mode == KILLER && RMSG != YEA
		    && (ch == KEY_UP || ch == KEY_DOWN || ch == KEY_PGUP
			|| ch == KEY_PGDN || ch == Ctrl('S')
			|| ch == Ctrl('T'))) {
			k_getdata_val = ch;
			break;
		}
		if (ch == '\n' || ch == '\r')
			break;
		if (ch == Ctrl('R')) {
			enabledbchar = ~enabledbchar & 1;
			continue;
		}
		if (ch == '\177' || ch == Ctrl('H')) {
			int p;
			if (curr == 0)
				continue;
			p = ed_utf8_prev(buf, curr);
			memmove(buf + p, buf + curr, clen - curr + 1);
			clen -= curr - p;
			curr = p;
			move(y, x);
			prints("%s", buf);
			clrtoeol();
			move(y, x + ed_utf8_str_width(buf, curr));
			continue;
		}
		if (ch == KEY_DEL) {
			int e, n;
			if (curr >= clen)
				continue;
			e = ed_utf8_next(buf, clen, curr);
			n = e - curr;
			memmove(buf + curr, buf + e, clen - e + 1);
			clen -= n;
			move(y, x);
			prints("%s", buf);
			clrtoeol();
			move(y, x + ed_utf8_str_width(buf, curr));
			continue;
		}
		if (ch == KEY_LEFT) {
			if (curr > 0) {
				curr = ed_utf8_prev(buf, curr);
				move(y, x + ed_utf8_str_width(buf, curr));
			}
			continue;
		}
		if (ch == Ctrl('E') || ch == KEY_END) {
			curr = clen;
			move(y, x + ed_utf8_str_width(buf, curr));
			continue;
		}
		if (ch == Ctrl('A') || ch == KEY_HOME) {
			curr = 0;
			move(y, x);
			continue;
		}
		if (ch == KEY_RIGHT) {
			if (curr < clen) {
				curr = ed_utf8_next(buf, clen, curr);
				move(y, x + ed_utf8_str_width(buf, curr));
			}
			continue;
		}
		if (ch >= 0x80 && ch <= 0xFF) {
			slen = ed_read_utf8_seq(ch, seq);
			if (slen <= 0)
				continue;
		} else if (isprint2(ch)) {
			seq[0] = (char)ch;
			slen = 1;
		} else
			continue;
		if (x + ed_utf8_str_width(buf, clen)
		    + ed_utf8_str_width(seq, slen) >= scr_cols
		    || curr + slen >= len)
			continue;
		memmove(buf + curr + slen, buf + curr, clen - curr + 1);
		memcpy(buf + curr, seq, slen);
		curr += slen;
		clen += slen;
		move(y, x);
		prints("%s", buf);
		clrtoeol();
		move(y, x + ed_utf8_str_width(buf, curr));
	}
	buf[clen] = '\0';
	if (echo) {
		move(y, x);
		prints("%s", buf);
		clrtoeol();
	}
	outc('\n');
	return clen;
}

int ZmodemRateLimit = 0;
int
raw_write(int fd, char *buf, int len)
{
	static int lastcounter = 0;
	int nowcounter;
#ifndef SSHBBS
	int i;
	int retlen = 0;
	int mylen;
	char *wb;
#endif
	static int bufcounter;
	if (ZmodemRateLimit) {
		nowcounter = time(0);
		if (lastcounter == nowcounter) {
			if (bufcounter >= ZMODEM_RATE) {
				sleep(1);
				nowcounter = time(0);
				bufcounter = len;
			} else
				bufcounter += len;
		} else {
			/*
			 * time clocked, clear bufcounter
			 */
			bufcounter = len;
		}
		lastcounter = nowcounter;
	}
#ifdef SSHBBS
	return ssh_write(fd, buf, len);
#else
	wb = malloc(len * 2);
	if (wb == NULL)
		return -1;
	for (i = 0; i < len; i++) {
		if ((unsigned char) buf[i] == 0xff) {
			wb[retlen++] = '\xff';
			wb[retlen++] = '\xff';
		} else if (buf[i] == 13) {
			wb[retlen++] = '\x1d';
			wb[retlen++] = '\x00';
		} else
			wb[retlen] = buf[i];
	}
	mylen = write(fd, wb, retlen);
	free(wb);
	return mylen;

#endif
}

int
raw_read(int fd, char *buf, int len)
{
#ifdef SSHBBS
	return ssh_read(fd, buf, len);
#else
	return read(fd, buf, len);
#endif
}

struct mgrow {
	int start, end;
};

static int
mg_build_rows(const char *buf, int blen, int startx, int col, int maxcol,
	      struct mgrow *rows, int maxrows)
{
	int i = 0, y = 0, x = startx;
	if (maxrows <= 0)
		return 0;
	rows[0].start = 0;
	while (i < blen) {
		unsigned int cp;
		int n = ed_utf8_decode(buf + i, blen - i, &cp);
		int cw;
		if (n <= 0) {
			i++;
			x++;
			continue;
		}
		if (cp == '\n' || cp == '\r') {
			rows[y].end = i + n;
			i += n;
			x = col;
			y++;
			if (y >= maxrows) {
				y = maxrows - 1;
				break;
			}
			rows[y].start = i;
			continue;
		}
		cw = ed_utf8_width_cp(cp);
		if (x + cw > maxcol + 1) {
			rows[y].end = i;
			x = col;
			y++;
			if (y >= maxrows) {
				y = maxrows - 1;
				break;
			}
			rows[y].start = i;
		}
		x += cw;
		i += n;
	}
	rows[y].end = blen;
	return y + 1;
}

static int
mg_draw(char *buf, int blen, int now, int starty, int startx, int col,
	int maxcol, int maxline, int *cursory, int *cursorx, int *endy)
{
	int i = 0, y = starty, x = startx, cy = starty, cx = startx;
	int shown_cur = 0;
	move(starty, startx);
	clrtoeol();
	while (i < blen) {
		unsigned int cp;
		int n = ed_utf8_decode(buf + i, blen - i, &cp);
		int cw;
		if (i == now) {
			cy = y;
			cx = x;
			shown_cur = 1;
		}
		if (n <= 0) {
			i++;
			continue;
		}
		if (cp == '\n' || cp == '\r') {
			clrtoeol();
			y++;
			x = col;
			move(y, x);
			clrtoeol();
			i += n;
			continue;
		}
		cw = ed_utf8_width_cp(cp);
		if (x + cw > maxcol + 1) {
			clrtoeol();
			y++;
			x = col;
			move(y, x);
			clrtoeol();
		}
		{
			char cbuf[8];
			if (n > 0 && n < (int)sizeof (cbuf)) {
				memcpy(cbuf, buf + i, n);
				cbuf[n] = '\0';
				prints("%s", cbuf);
			}
		}
		x += cw;
		i += n;
	}
	if (!shown_cur && now >= blen) {
		cy = y;
		cx = x;
	}
	clrtoeol();
	{
		int yy;
		for (yy = y + 1; yy <= starty + maxline && yy < t_lines - 1; yy++) {
			move(yy, col);
			clrtoeol();
		}
	}
	move(cy, cx);
	*cursory = cy;
	*cursorx = cx;
	*endy = y;
	return 0;
}

static int
mg_cur_col(const char *buf, int from, int to)
{
	int w = 0;
	while (from < to) {
		unsigned int cp;
		int n = ed_utf8_decode(buf + from, to - from, &cp);
		if (n <= 0) {
			from++;
			w++;
			continue;
		}
		w += ed_utf8_width_cp(cp);
		from += n;
	}
	return w;
}

int
multi_getdata(int line, int col, int maxcol, char *prompt, char *buf, int len,
	      int maxline, int clearlabel)
{
	int ch, x, y, startx, starty, now, blen, slen;
	int cursory = 0, cursorx = 0, endy = 0;
	char seq[8];
	struct mgrow rows[128];
	extern int RMSG;

	if (clearlabel == 1)
		buf[0] = 0;
	move(line, col);
	if (prompt)
		prints("%s", prompt);
	getyx(&starty, &startx);
	now = strlen(buf);

	while (1) {
		blen = strlen(buf);
		if (now > blen)
			now = blen;
		mg_draw(buf, blen, now, starty, startx, col, maxcol, maxline,
			&cursory, &cursorx, &endy);
		ch = igetkey();
		if (ch == '\n' || ch == '\r')
			break;
		if (1 == RMSG
		    && (KEY_UP == ch || KEY_DOWN == ch || Ctrl('Z') == ch
			|| Ctrl('A') == ch)
		    && (!buf[0]))
			return -ch;
		slen = 0;
		if (ch >= 0x80 && ch <= 0xFF)
			slen = ed_read_utf8_seq(ch, seq);
		switch (ch) {
		case Ctrl('Q'):
			if (endy - starty + 1 < maxline && blen + 1 < len - 1) {
				memmove(buf + now + 1, buf + now, blen - now + 1);
				buf[now++] = '\n';
			}
			break;
		case KEY_UP:
		case KEY_DOWN:
		{
			int nr, i, currow = 0, oldrow, want, w, best;
			nr = mg_build_rows(buf, blen, startx, col, maxcol,
					   rows, 128);
			for (i = 0; i < nr; i++)
				if (now >= rows[i].start
				    && (now < rows[i].end || i == nr - 1)) {
					currow = i;
					break;
				}
			oldrow = currow;
			if (ch == KEY_UP) {
				if (currow == 0)
					break;
				currow--;
			} else {
				if (currow >= nr - 1)
					break;
				currow++;
			}
			i = now;
			if (i > rows[oldrow].end)
				i = rows[oldrow].end;
			want = mg_cur_col(buf, rows[oldrow].start, i);
			i = rows[currow].start;
			w = 0;
			best = i;
			while (i < rows[currow].end) {
				unsigned int cp;
				int n = ed_utf8_decode(buf + i, rows[currow].end - i, &cp);
				if (n <= 0)
					break;
				if (cp == '\n' || cp == '\r')
					break;
				if (w + ed_utf8_width_cp(cp) > want)
					break;
				w += ed_utf8_width_cp(cp);
				i += n;
				best = i;
			}
			now = best;
			break;
		}
		case '\177':
		case Ctrl('H'):
			if (now > 0) {
				int p = ed_utf8_prev(buf, now);
				memmove(buf + p, buf + now, blen - now + 1);
				now = p;
			}
			break;
		case KEY_DEL:
			if (now < blen) {
				int e = ed_utf8_next(buf, blen, now);
				memmove(buf + now, buf + e, blen - e + 1);
			}
			break;
		case KEY_LEFT:
			if (now > 0)
				now = ed_utf8_prev(buf, now);
			break;
		case KEY_RIGHT:
			if (now < blen)
				now = ed_utf8_next(buf, blen, now);
			break;
		case KEY_HOME:
		case Ctrl('A'):
			while (now > 0 && buf[now - 1] != '\n' && buf[now - 1] != '\r')
				now--;
			break;
		case KEY_END:
		case Ctrl('E'):
			while (now < blen && buf[now] != '\n' && buf[now] != '\r')
				now++;
			break;
		case KEY_PGUP:
			now = 0;
			break;
		case KEY_PGDN:
			now = blen;
			break;
		case Ctrl('Y'):
		{
			int a = now, b = now;
			while (a > 0 && buf[a - 1] != '\n' && buf[a - 1] != '\r')
				a--;
			while (b < blen && buf[b] != '\n' && buf[b] != '\r')
				b++;
			if (b < blen)
				b++;
			memmove(buf + a, buf + b, blen - b + 1);
			now = a;
			break;
		}
		default:
			if ((ch >= 0x80 && ch <= 0xFF) || isprint2(ch)) {
				if (ch >= 0x80 && ch <= 0xFF) {
					if (slen <= 0)
						break;
				} else {
					seq[0] = (char)ch;
					slen = 1;
				}
				if (blen + slen < len - 1) {
					memmove(buf + now + slen, buf + now,
						blen - now + 1);
					memcpy(buf + now, seq, slen);
					now += slen;
					blen += slen;
					if (mg_build_rows(buf, blen, startx, col,
							  maxcol, rows, 128) > maxline) {
						now -= slen;
						blen -= slen;
						memmove(buf + now, buf + now + slen,
							blen - now + 1);
					}
				}
			}
			break;
		}
	}
	return endy - starty + 1;
}

void
switchSIGALRM(int on)
{
	if (!on) {
		canProcessSIGALRM = 0;
		return;
	}
	canProcessSIGALRM = 1;
	if (occurredSIGALRM) {
		sigset_t set, oldset;
		struct sigaction oldact;
		sigemptyset(&set);
		sigaddset(&set, SIGALRM);
		sigprocmask(SIG_BLOCK, &set, &oldset);
		sigaction(SIGALRM, NULL, &oldact);
		if (handlerSIGALRM && handlerSIGALRM == oldact.sa_handler)
			handlerSIGALRM(1);
		sigprocmask(SIG_SETMASK, &oldset, NULL);
		occurredSIGALRM = 0;
	}
}

void
switchSIGUSR2(int on)
{
	if (!on) {
		canProcessSIGUSR2 = 0;
		return;
	}
	canProcessSIGUSR2 = 1;
	if (occurredSIGUSR2) {
		sigset_t set, oldset;
		sigemptyset(&set);
		sigaddset(&set, SIGUSR2);
		sigprocmask(SIG_BLOCK, &set, &oldset);
		r_msg(0);
		sigprocmask(SIG_SETMASK, &oldset, NULL);
		occurredSIGUSR2 = 0;
	}
}

void
show_message(msg)
char msg[];
{

	move(t_lines - 1, 0);
	clrtoeol();
	if (msg != NULL)
		prints("\033[1m%s\033[m", msg);
}

void
bell()
{
	char sound;
	if (USERDEFINE(currentuser, DEF_SOUNDMSG)) {
		sound = Ctrl('G');
		output(&sound, 1);
	}
}

int
pressanykey()
{
	extern int showansi;

	showansi = 1;
	move(t_lines - 1, 0);
	clrtoeol();
	prints
	    ("\033[m                                \033[5;1;33m按任何键继续...\033[m");
	egetch();
	move(t_lines - 1, 0);
	clrtoeol();
	return 0;
}

int
pressreturn()
{
	extern int showansi;
	char buf[3];

	showansi = 1;
	move(t_lines - 1, 0);
	clrtoeol();
	getdata(t_lines - 1, 0,
		"                              \033[1;33m请按 ◆\033[5;36mEnter\033[m\033[1;33m◆ 继续\033[m",
		buf, 2, NOECHO, YEA);
	move(t_lines - 1, 0);
	clrtoeol();
	return 0;
}

int
askyn(str, defa, gobottom)
char str[STRLEN];
int defa, gobottom;
{
	int x, y;
	char realstr[280];
	char ans;

	snprintf(realstr, sizeof (realstr), "%s (Y/N)? [%c]: ", str,
		 (defa) ? 'Y' : 'N');
	if (gobottom)
		move(t_lines - 1, 0);
	getyx(&x, &y);
	clrtoeol();
	ans = askone(x, y, realstr, "YN", (defa) ? 'Y' : 'N');
	outc('\n');
	if (ans == 'Y')
		return 1;
	else
		return 0;
}

void
printdash(mesg)
char *mesg;
{
	char buf[80], *ptr;
	int len;

	memset(buf, '=', 79);
	buf[79] = '\0';
	if (mesg != NULL) {
		len = strlen(mesg);
		if (len > 76)
			len = 76;
		ptr = &buf[40 - len / 2];
		ptr[-1] = ' ';
		ptr[len] = ' ';
		strncpy(ptr, mesg, len);
	}
	prints("%s\n", buf);
}
