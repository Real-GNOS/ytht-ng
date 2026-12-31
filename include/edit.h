/*
    Pirate Bulletin Board System
    Copyright (C) 1990, Edward Luke, lush@Athena.EE.MsState.EDU
    Eagles Bulletin Board System
    Copyright (C) 1992, Raymond Rocker, rocker@rock.b11.ingr.com
                        Guy Vega, gtvega@seabass.st.usm.edu
                        Dominic Tynes, dbtynes@seabass.st.usm.edu
    Firebird Bulletin Board System
    Copyright (C) 1996, Hsien-Tsung Chang, Smallpig.bbs@bbs.cs.ccu.edu.tw
                        Peng Piaw Foong, ppfoong@csie.ncu.edu.tw
    
    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 1, or (at your option)
    any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.
*/
#define MAXLINELEN 80 
#define EXTRALEN 20
#define MAXLINESTORE (MAXLINELEN * 4 + 8)
#define REAL_ABORT -1
#define KEEP_EDITING -2
#define POST_NOREPLY -3

struct textLine {
        struct textLine *prev, *next;
        char text[MAXLINESTORE];
        int len;
	char br, changed, selected; //selected 被选择区域的起始行值为 1, 其它被选择行值为 2
};

struct edit {
        struct textLine *firstline, *curline;
        int line, col, colcur, linecur; //col: 光标的字节位置; colcur: 对应的显示位置
        int position;           //上下移动光标时试图去的位置
        int overwrite;          //覆盖方式或者插入方式
        int redrawall;
};

/* UTF-8 editor helpers (implemented with libicu in src/io.c) */
int ed_utf8_expected(unsigned char c);
int ed_utf8_decode(const char *s, int len, unsigned int *cp);
int ed_utf8_encode(unsigned int cp, char *out, int outsize);
int ed_utf8_width_cp(unsigned int cp);
int ed_utf8_str_width(const char *s, int len);
int ed_utf8_prev(const char *s, int pos);
int ed_utf8_next(const char *s, int len, int pos);
int ed_read_utf8_seq(int first, char *out);

/* Kitty terminal protocol support (implemented in src/io.c) */
extern int terminal_is_kitty;
extern int terminal_kitty_keyboard;
extern int terminal_kitty_graphics;
extern int terminal_focus_tracked;
extern int terminal_focused;
extern int terminal_sgr_pixels;
extern int terminal_mouse_enabled;
extern int terminal_mouse_x, terminal_mouse_y;
extern char terminal_type[128];
void telnet_probe_ttype(void);
void telnet_sync_size(void);
void terminal_input_modes_disable(void);
int kitty_has_dropped_image(void);
int kitty_take_dropped_image(char *out, int outsize);
void kitty_show_image_file(const char *path, int cols);
void kitty_clear_images(void);
extern int kitty_inline_avail_rows;
int kitty_inline_image_rows(const char *name, const char *path, int maxcols);
int kitty_print_inline_image(const char *name, const char *path, int maxcols);
void screen_begin_raw_inline(void);
void screen_end_raw_inline(int rows);
