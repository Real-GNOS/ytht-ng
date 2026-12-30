/*
 * ICU based Simplified/Traditional conversion for ytht-ng.
 *
 * Internal strings and on-disk data are UTF-8 (Simplified Chinese).  The
 * historic Big5 terminal mode is now a UTF-8 Traditional Chinese mode:
 * "gb2big" converts internal UTF-8 to Traditional Chinese UTF-8 for output,
 * and "big2gb" converts Traditional Chinese UTF-8 input back to Simplified
 * UTF-8 for storage.  No Big5 byte encoding or GB<->Big5 tables are used.
 */
#include <stdlib.h>
#include <string.h>
#include <unicode/utrans.h>
#include <unicode/ustring.h>
#include <unicode/utf8.h>
#include <unicode/ucnv.h>

#include "ythtlib.h"
#include "convcode.h"

#define MAX_INST 2
#define PEND_MAX 8

typedef struct {
	UTransliterator *tr;
	const char *name;
	unsigned char pend[PEND_MAX];
	int pendlen;
	char *out;
	size_t outcap;
} ConvCtx;

typedef struct {
	ConvCtx s2t;
	ConvCtx t2s;
} ConvPair;

static ConvPair ctxs[MAX_INST];

static void
ctx_close(ConvCtx *c)
{
	if (c->tr)
		utrans_close(c->tr);
	free(c->out);
	memset(c, 0, sizeof(*c));
}

static char *
ctx_reserve(ConvCtx *c, size_t need)
{
	char *p;
	if (need <= c->outcap)
		return c->out;
	p = realloc(c->out, need + 1);
	if (!p)
		return NULL;
	c->out = p;
	c->outcap = need + 1;
	return c->out;
}

static int
ctx_open(ConvCtx *c, const char *name)
{
	UChar id[64];
	UErrorCode err = U_ZERO_ERROR;
	if (c->tr)
		return 0;
	c->name = name;
	u_uastrcpy(id, name);
	c->tr = utrans_openU(id, -1, UTRANS_FORWARD, NULL, 0, NULL, &err);
	if (U_FAILURE(err) || !c->tr)
		return -1;
	return 0;
}

void
conv_init(void)
{
	int i;
	for (i = 0; i < MAX_INST; i++) {
		ctx_close(&ctxs[i].s2t);
		ctx_close(&ctxs[i].t2s);
	}
}

int
sgb2big(char *str0, int len)
{
	int plen = len;
	char *out;
	if (!str0 || len <= 0)
		return 0;
	conv_init();
	out = gb2big(str0, &plen, 0);
	if (!out || plen < 0 || plen > len) {
		/* converted text does not fit: keep original */
		return 0;
	}
	memcpy(str0, out, plen);
	if (plen < len)
		str0[plen] = '\0';
	return 0;
}

int
sbig2gb(char *str0, int len)
{
	int plen = len;
	char *out;
	if (!str0 || len <= 0)
		return 0;
	conv_init();
	out = big2gb(str0, &plen, 0);
	if (!out || plen < 0 || plen > len) {
		return 0;
	}
	memcpy(str0, out, plen);
	if (plen < len)
		str0[plen] = '\0';
	return 0;
}

static char *
ctx_convert(ConvCtx *c, const char *name, char *s, int *plen)
{
	int inlen, cut, i, need, u16len, ulen;
	UErrorCode err;
	unsigned char *work;
	int wlen;
	UChar *src16 = NULL, *buf = NULL;
	int32_t u16cap;
	static const char *empty = "";

	if (ctx_open(c, name) != 0) {
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	inlen = plen ? *plen : 0;
	if (inlen <= 0 && c->pendlen == 0) {
		if (plen)
			*plen = 0;
		return s;
	}
	wlen = c->pendlen + inlen;
	work = malloc(wlen + 1);
	if (!work) {
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	if (c->pendlen)
		memcpy(work, c->pend, c->pendlen);
	if (inlen > 0)
		memcpy(work + c->pendlen, s, inlen);
	c->pendlen = 0;

	/* Leave an incomplete trailing UTF-8 sequence for the next call. */
	cut = wlen;
	i = wlen;
	while (i > 0 && (work[i - 1] & 0xC0) == 0x80 && wlen - i < 3)
		i--;
	if (i > 0) {
		unsigned char lead = work[i - 1];
		need = U8_LENGTH(lead);
		if (need <= 1)
			need = 1;
		if (wlen - (i - 1) < need)
			cut = i - 1;
	}
	if (cut < wlen) {
		int tail = wlen - cut;
		if (tail > PEND_MAX)
			tail = PEND_MAX;
		memcpy(c->pend, work + wlen - tail, tail);
		c->pendlen = tail;
	}

	err = U_ZERO_ERROR;
	u16len = 0;
	u_strFromUTF8WithSub(NULL, 0, &u16len, (const char *)work, cut,
			     0xFFFD, NULL, &err);
	if (err != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(err)) {
		free(work);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	src16 = malloc((u16len + 1) * sizeof(UChar));
	if (!src16) {
		free(work);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	err = U_ZERO_ERROR;
	u_strFromUTF8WithSub(src16, u16len + 1, NULL, (const char *)work, cut,
			     0xFFFD, NULL, &err);
	free(work);
	if (U_FAILURE(err)) {
		free(src16);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	u16cap = u16len * 4 + 64;
	buf = malloc((u16cap + 1) * sizeof(UChar));
	if (!buf) {
		free(src16);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	for (;;) {
		int32_t tlen = u16len, limit = u16len;
		memcpy(buf, src16, (u16len + 1) * sizeof(UChar));
		err = U_ZERO_ERROR;
		utrans_transUChars(c->tr, buf, &tlen, u16cap, 0, &limit, &err);
		if (err == U_BUFFER_OVERFLOW_ERROR) {
			int32_t ncap = (tlen > u16cap) ? tlen : u16cap * 2;
			UChar *nb = realloc(buf, (ncap + 64) * sizeof(UChar));
			if (!nb)
				break;
			buf = nb;
			u16cap = ncap + 64;
			continue;
		}
		if (U_FAILURE(err))
			break;
		free(src16);
		err = U_ZERO_ERROR;
		ulen = 0;
		u_strToUTF8WithSub(NULL, 0, &ulen, buf, tlen, 0xFFFD, NULL,
				   &err);
		if (err != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(err)) {
			free(buf);
			if (plen)
				*plen = 0;
			return (char *)empty;
		}
		if (!ctx_reserve(c, (size_t)ulen + 1)) {
			free(buf);
			if (plen)
				*plen = 0;
			return (char *)empty;
		}
		err = U_ZERO_ERROR;
		u_strToUTF8WithSub(c->out, (int)c->outcap, NULL, buf, tlen,
				   0xFFFD, NULL, &err);
		free(buf);
		if (U_FAILURE(err)) {
			if (plen)
				*plen = 0;
			return (char *)empty;
		}
		c->out[ulen] = '\0';
		if (plen)
			*plen = ulen;
		return c->out;
	}
	free(src16);
	free(buf);
	if (plen)
		*plen = 0;
	return (char *)empty;
}

/*
 * Internal UTF-8 (Simplified) -> display UTF-8 (Traditional).
 * Kept the historic function name used by io.c.
 */
char *
gb2big(char *s, int *plen, int inst)
{
	if (inst < 0 || inst >= MAX_INST)
		inst = 0;
	return ctx_convert(&ctxs[inst].s2t, "Simplified-Traditional", s, plen);
}

/*
 * Display UTF-8 (Traditional) -> internal UTF-8 (Simplified).
 * Kept the historic function name used by io.c.
 */
char *
big2gb(char *s, int *plen, int inst)
{
	if (inst < 0 || inst >= MAX_INST)
		inst = 0;
	return ctx_convert(&ctxs[inst].t2s, "Traditional-Simplified", s, plen);
}

/*
 * Legacy data guard.
 *
 * Everything ytht-ng writes is UTF-8, but archives carried over from the GBK
 * era (and third party files dropped into the tree) may still hold GBK bytes.
 * Validate strictly first: only a buffer that cannot be UTF-8 at all is handed
 * to ICU as GB18030 (a superset of GBK), so pure UTF-8 passes through byte for
 * byte and no data is ever rewritten on disk.
 */
int
is_valid_utf8(const char *s, int len)
{
	const unsigned char *p = (const unsigned char *)s;
	int i = 0, need, k;
	unsigned int cp;

	if (!s || len < 0)
		return 0;
	while (i < len) {
		unsigned char c = p[i];
		if (c < 0x80) {
			i++;
			continue;
		}
		if (c < 0xC2)	/* stray continuation byte or overlong lead */
			return 0;
		if (c < 0xE0) {
			need = 1;
			cp = c & 0x1F;
		} else if (c < 0xF0) {
			need = 2;
			cp = c & 0x0F;
		} else if (c < 0xF5) {
			need = 3;
			cp = c & 0x07;
		} else {
			return 0;
		}
		if (i + need >= len)
			return 0;
		for (k = 1; k <= need; k++) {
			if ((p[i + k] & 0xC0) != 0x80)
				return 0;
			cp = (cp << 6) | (p[i + k] & 0x3F);
		}
		if (need == 2 && cp < 0x800)
			return 0;
		if (need == 3 && cp < 0x10000)
			return 0;
		if (cp > 0x10FFFF)
			return 0;
		if (cp >= 0xD800 && cp <= 0xDFFF)	/* surrogates */
			return 0;
		i += need + 1;
	}
	return 1;
}

/*
 * Convert a non-UTF-8 (i.e. GBK/GB18030) buffer to UTF-8.  The caller owns the
 * returned buffer; NULL means "could not convert, keep the original bytes".
 */
char *
conv_to_utf8(const char *s, int len, int *outlen)
{
	UErrorCode err = U_ZERO_ERROR;
	int32_t cap, n;
	char *out;

	if (outlen)
		*outlen = 0;
	if (!s || len <= 0)
		return NULL;
	cap = (int32_t)len * 4 + 16;
	out = malloc((size_t)cap + 1);
	if (!out)
		return NULL;
	n = ucnv_convert("UTF-8", "GB18030", out, cap, s, len, &err);
	if (U_FAILURE(err) || n < 0) {
		free(out);
		return NULL;
	}
	out[n] = '\0';
	if (outlen)
		*outlen = (int)n;
	return out;
}
