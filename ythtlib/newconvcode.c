/*
 * ICU based encoding conversion for ytht-ng.
 *
 * Internal strings and on-disk data are UTF-8.  Legacy Big5 terminals are
 * still supported: "gb2big" converts internal UTF-8 to Big5 for output and
 * "big2gb" converts Big5 input back to UTF-8.  The old GB2312<->Big5 tables
 * are no longer used.
 */
#include <stdlib.h>
#include <string.h>
#include <unicode/ucnv.h>
#include <unicode/ustring.h>
#include <unicode/utf8.h>

#include "ythtlib.h"
#include "convcode.h"

#define MAX_INST 2
#define PEND_MAX 8

typedef struct {
	UConverter *to_u;	/* Big5 bytes -> UChar */
	UConverter *from_u;	/* UChar -> Big5 bytes */
	unsigned char pend[PEND_MAX];
	int pendlen;
	char *out;
	size_t outcap;
} ConvCtx;

static ConvCtx ctxs[MAX_INST];

static void
ctx_free(ConvCtx *c)
{
	if (c->to_u)
		ucnv_close(c->to_u);
	if (c->from_u)
		ucnv_close(c->from_u);
	free(c->out);
	memset(c, 0, sizeof(*c));
}

static int
ctx_open(ConvCtx *c)
{
	UErrorCode err = U_ZERO_ERROR;
	if (c->to_u && c->from_u)
		return 0;
	ctx_free(c);
	c->to_u = ucnv_open("Big5", &err);
	if (U_FAILURE(err)) {
		ctx_free(c);
		return -1;
	}
	err = U_ZERO_ERROR;
	c->from_u = ucnv_open("Big5", &err);
	if (U_FAILURE(err)) {
		ctx_free(c);
		return -1;
	}
	err = U_ZERO_ERROR;
	ucnv_setToUCallBack(c->to_u, UCNV_TO_U_CALLBACK_SUBSTITUTE, NULL,
			    NULL, NULL, &err);
	err = U_ZERO_ERROR;
	ucnv_setFromUCallBack(c->from_u, UCNV_FROM_U_CALLBACK_SUBSTITUTE, NULL,
			      NULL, NULL, &err);
	return 0;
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

void
conv_init(void)
{
	int i;
	for (i = 0; i < MAX_INST; i++)
		ctx_free(&ctxs[i]);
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

/*
 * UTF-8 -> Big5 (kept the historic function name).
 * Handles a trailing partial UTF-8 sequence across calls and returns a
 * pointer to an internal buffer; *plen is set to the output byte count.
 */
char *
gb2big(char *s, int *plen, int inst)
{
	ConvCtx *c;
	int inlen, cut, i, need, u16len, blen;
	UErrorCode err;
	unsigned char *work;
	int wlen;
	UChar *u16 = NULL;
	static const char *empty = "";

	if (inst < 0 || inst >= MAX_INST)
		inst = 0;
	c = &ctxs[inst];
	if (ctx_open(c) != 0) {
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
	u16 = malloc((u16len + 1) * sizeof(UChar));
	if (!u16) {
		free(work);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	err = U_ZERO_ERROR;
	u_strFromUTF8WithSub(u16, u16len + 1, NULL, (const char *)work, cut,
			     0xFFFD, NULL, &err);
	free(work);
	if (U_FAILURE(err)) {
		free(u16);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}

	err = U_ZERO_ERROR;
	blen = ucnv_fromUChars(c->from_u, NULL, 0, u16, u16len, &err);
	if (err != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(err)) {
		free(u16);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	if (!ctx_reserve(c, (size_t)blen + 1)) {
		free(u16);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	err = U_ZERO_ERROR;
	blen = ucnv_fromUChars(c->from_u, c->out, (int)c->outcap, u16, u16len,
			       &err);
	free(u16);
	if (U_FAILURE(err)) {
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	c->out[blen] = '\0';
	if (plen)
		*plen = blen;
	return c->out;
}

/*
 * Big5 -> UTF-8 (kept the historic function name).
 * Handles a trailing Big5 lead byte across calls.
 */
char *
big2gb(char *s, int *plen, int inst)
{
	ConvCtx *c;
	int inlen, wlen, cut, u16len, ulen;
	UErrorCode err;
	unsigned char *work;
	UChar *u16 = NULL;
	static const char *empty = "";

	if (inst < 0 || inst >= MAX_INST)
		inst = 0;
	c = &ctxs[inst];
	if (ctx_open(c) != 0) {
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

	cut = wlen;
	if (wlen > 0) {
		unsigned char last = work[wlen - 1];
		/* Big5 leads are 0x81..0xFE; trail is 0x40..0x7E or 0xA1..0xFE */
		if (last >= 0x81 && last <= 0xFE) {
			c->pend[0] = last;
			c->pendlen = 1;
			cut = wlen - 1;
		}
	}

	err = U_ZERO_ERROR;
	u16len = ucnv_toUChars(c->to_u, NULL, 0, (const char *)work, cut,
			       &err);
	if (err != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(err)) {
		free(work);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	u16 = malloc((u16len + 1) * sizeof(UChar));
	if (!u16) {
		free(work);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	err = U_ZERO_ERROR;
	u16len = ucnv_toUChars(c->to_u, u16, u16len + 1, (const char *)work,
			       cut, &err);
	free(work);
	if (U_FAILURE(err)) {
		free(u16);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}

	err = U_ZERO_ERROR;
	ulen = 0;
	u_strToUTF8WithSub(NULL, 0, &ulen, u16, u16len, 0xFFFD, NULL, &err);
	if (err != U_BUFFER_OVERFLOW_ERROR && U_FAILURE(err)) {
		free(u16);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	if (!ctx_reserve(c, (size_t)ulen + 1)) {
		free(u16);
		if (plen)
			*plen = 0;
		return (char *)empty;
	}
	err = U_ZERO_ERROR;
	u_strToUTF8WithSub(c->out, (int)c->outcap, NULL, u16, u16len,
			   0xFFFD, NULL, &err);
	free(u16);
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