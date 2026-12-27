/* 
   	program name: worker.c
   	Chinese name: 推箱子
   	this program is a GNU free software 
   	first written by period.bbs@smth.org 
   	             and cityhunter.bbs@smth.org, Nov 11, 1998(?)
   	rewitten by zhch.bbs@bbs.nju.edu.cn, Nov 27, 2000

   	使用方法, 把worker放在bin目录, map.dat放在bbs home目录,
	然后在bbs中用system调用:
	(如果mkcfraw出错, 屏蔽掉telnet_init, 但这样就只能在bbs中调用了)

	cc worker.c -o worker
	cp worker ~/bin
	cp map.dat ~
*/

#include <stdio.h>
#include <termios.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>
#include "bbsconfig.h"
#include "bbs.h"

#define WORKERPATH MY_BBS_HOME "/etc/worker/"
#define NUMREC 20

char genbuf[256];
#define KEY_UP 		'A'
#define KEY_DOWN	'B'
#define KEY_RIGHT	'C'
#define KEY_LEFT	'D'

#define move(y, x) printf("[%d;%dH", y+1, x*2+1)
#define clear() printf("[H[J")
#define pressanykey() inkey()
#define fatal(s) printf("Fatal error: %s!\r\n", s); quit()
#define refresh() fflush(stdout)

int map_data[100][20][30];
int map_now[20][30];
int map_total = 1;

int stage = 0, steps = 0;
int now_y, now_x;

char topID[NUMREC][20], topFROM[NUMREC][20], prize[NUMREC][3];
int topStage[NUMREC], topSteps[NUMREC];
char userid[20] = "null.", fromhost[20] = "unknown.";
int lastMaxStage = 0;		//上次的最后一关（推过的关后面的新一关）

struct history {
	int max;
	char y0[10000];
	char x0[10000];
	char y1[10000];
	char x1[10000];
} my_history;

struct termios __t, __t0;
int ttymode = 0;

void win_loadrec(void);
void win_saverec(void);
void win_showrec(void);
void win_checkrec(void);
void win_sort(void);

int
telnet_init()
{
	if (tcgetattr(0, &__t0) >= 0) {
		ttymode = 1;
		cfmakeraw(&__t);
		tcsetattr(0, TCSANOW, &__t);
	}
	return 0;
}

int
quit()
{
	if (ttymode)
		tcsetattr(0, TCSANOW, &__t0);
	exit(0);
}

int
_inkey()
{
	char c;
	if (read(0, &c, 1) <= 0)
		quit();
	return c;
}

int
inkey()
{
	int c;
	refresh();
	c = _inkey();
	if (c == 3 || c == 4)
		quit();
	if (c == 127)
		c = 8;
	if (c != 27)
		return c;
	c = _inkey();
	c = _inkey();
	if (c >= 'A' && c <= 'D')
		return c;
	return 0;
}

char *
map_char(int n)
{
	if (n & 8)
		return "■";
	if (n & 4)
		return "□";
	if (n & 2)
		return "⊙";
	if (n & 1)
		return "·";
	return "  ";
}

int
map_init()
{
	FILE *fp;
	int map_y = 0, map_x = 0;
	fp = fopen(WORKERPATH "/map.dat", "r");
	if (fp == NULL)
		return 0;
	map_x = 0;
	while (1) {
		bzero(genbuf, 80);
		if (fgets(genbuf, 80, fp) <= 0)
			break;
		if (genbuf[0] == '-') {
			map_y = 0;
			map_total++;
		}
		for (map_x = 0; map_x < 30; map_x++) {
			if (!strncmp(genbuf + map_x * 2, map_char(1), 2))
				map_data[map_total - 1][map_y][map_x] = 1;
			if (!strncmp(genbuf + map_x * 2, map_char(2), 2))
				map_data[map_total - 1][map_y][map_x] = 2;
			if (!strncmp(genbuf + map_x * 2, map_char(4), 2))
				map_data[map_total - 1][map_y][map_x] = 4;
			if (!strncmp(genbuf + map_x * 2, map_char(8), 2))
				map_data[map_total - 1][map_y][map_x] = 8;
		}
		if (map_y < 20)
			map_y++;
	}
	fclose(fp);
	return 1;
}

int
map_show()
{
	int m, n;
	clear();
	for (n = 0; n < 20; n++) {
		for (m = 0; m < 30; m++)
			printf("%2.2s", map_char(map_now[n][m]));
		printf("\r\n");
	}
	move(20, 0);
	printf
	    ("[44m                                                                        [m");
	move(19, 0);
	printf
	    ("功能键  [1;32m↑[m [1;32m↓ [m[1;32m←[m [1;32m→[m移动  ' ' [1;32m^C[m [1;32m^D[m退出  [1;32mBackSpace[m悔棋  [1;32m^L[m刷新  [1;32mTAB[m重开\r\n");
	move(now_y, now_x);
	return 0;
}

int
map_show_pos(int y, int x)
{
	int c = map_now[y][x];
	move(y, x);
	if (c == 5)
		printf("[1;32m%2.2s[m", map_char(c));
	else
		printf("%2.2s", map_char(c));
	return 0;
}

int
check_if_win()
{
	int m, n;
	for (n = 0; n < 20; n++)
		for (m = 0; m < 30; m++)
			if (map_now[n][m] == 1 || map_now[n][m] == 3)
				return 0;
	return 1;
}

int
find_y_x(int *y, int *x)
{
	int m, n;
	for (n = 0; n < 20; n++)
		for (m = 0; m < 30; m++)
			if (map_now[n][m] & 2) {
				*x = m;
				*y = n;
				return 1;
			};
	return 0;
}

void
map_move(int y0, int x0, int y1, int x1)
{
	int b0, f0, b1;
	b0 = map_now[y0][x0] & 1;
	f0 = map_now[y0][x0] & 6;
	b1 = map_now[y1][x1] & 1;
	map_now[y1][x1] = f0 | b1;
	map_now[y0][x0] = b0;
	map_show_pos(y0, x0);
	map_show_pos(y1, x1);
	move(20, 0);
	printf
	    ("[0;44m[[1;33m推箱子 v1127[0;44m]    [第 [1;33m%d[0;44m 关] [第 [1;33m%d[0;44m 步] [From (%d,%d) to (%d,%d)] [m",
	     stage, my_history.max, y0, x0, y1, x1);
}

int
main(int n, char *cmd[])
{
	int c, m, i;
	int dx, dy;

	telnet_init();
	if (map_init() == 0)
		printf("map.dat error\n");
	if (n >= 2) {
		char buf[40];
		strsncpy(userid, cmd[1], sizeof (userid));
		readuservalue(userid, "worker.laststage", buf, sizeof (buf));
		lastMaxStage = atoi(buf);
		if (lastMaxStage >= map_total)
			lastMaxStage = map_total - 1;
		stage = lastMaxStage;
	}
	if (n >= 3)
		strsncpy(fromhost, cmd[2], sizeof (fromhost));

	if (stage == 0) {
		clear();
		printf("欢迎光临[1;32m推箱子[m游戏。\r\n");
		printf
		    ("规则很简单，只需把所有的'□'都推到'·'上面去(会变成绿色)就过关了。\r\n");
		printf("但玩起来难度可是相当大的，不要轻视喔。\r\n");
		pressanykey();
		goto start;
	}

	win_showrec();
	clear();

	printf("请用方向键选关, 回车键确认: %d ", stage);
	move(0, 14);
	while (1) {
		c = inkey();
		if ((c == KEY_LEFT || c == KEY_UP) && stage > 0)
			stage--;
		if ((c == KEY_RIGHT || c == KEY_DOWN) && stage < lastMaxStage)
			stage++;
		if (c == 10 || c == 13)
			break;
		if (c == 3 || c == 4 || c == 32)
			quit();
		move(0, 14);
		printf("%d  ", stage);
		move(0, 14);
	}

      start:
	if (stage < 0 || stage >= map_total)
		stage = 0;
	clear();
	printf("推箱子: 第 [1;32m%d[m 关:\033[m", stage);
	move(20, 0);
	refresh();
	sleep(1);
      start2:
	for (n = 0; n < 20; n++)
		for (m = 0; m < 30; m++)
			map_now[n][m] = map_data[stage][n][m];
	if (!find_y_x(&now_y, &now_x))
		printf("stage error\n");
	map_show();
	bzero(&my_history, sizeof (my_history));
	while (1) {
		c = inkey();
		if (my_history.max >= 1999) {
			move(21, 0);
			printf("你用了2000步还没有过关! GAME OVER.");
			quit();
		}
		dx = 0;
		dy = 0;
		if (c == 8 && my_history.max > 0) {
			my_history.max--;
			i = my_history.max;
			map_move(my_history.y1[i], my_history.x1[i],
				 my_history.y0[i], my_history.x0[i]);
			find_y_x(&now_y, &now_x);
			move(now_y, now_x);
			continue;
		}

		if (c == ' ')
			quit();
		if (c == '')
			map_show();
		if (c == 9)
			goto start2;

		if (c == KEY_UP)
			dy = -1;
		if (c == KEY_DOWN)
			dy = 1;
		if (c == KEY_LEFT)
			dx = -1;
		if (c == KEY_RIGHT)
			dx = 1;

		if (dx == 0 && dy == 0)
			continue;

		if (map_now[now_y + dy][now_x + dx] & 4)
			if (map_now[now_y + dy * 2][now_x + dx * 2] < 2) {
				map_move(now_y + dy, now_x + dx, now_y + dy * 2,
					 now_x + dx * 2);
				i = my_history.max;
				my_history.y0[i] = now_y + dy;
				my_history.x0[i] = now_x + dx;
				my_history.y1[i] = now_y + dy * 2;
				my_history.x1[i] = now_x + dx * 2;
				my_history.max++;
			}
		if (map_now[now_y + dy][now_x + dx] < 2) {
			map_move(now_y, now_x, now_y + dy, now_x + dx);
			i = my_history.max;
			my_history.y0[i] = now_y;
			my_history.x0[i] = now_x;
			my_history.y1[i] = now_y + dy;
			my_history.x1[i] = now_x + dx;
			my_history.max++;
		}
		if (check_if_win())
			break;
		find_y_x(&now_y, &now_x);
		move(now_y, now_x);
	}
	move(19, 0);
	printf("祝贺你, 你成功了！");
	steps = my_history.max;
	win_checkrec();

	stage++;
	if (stage > lastMaxStage) {
		lastMaxStage = stage;
		if (strcmp(userid, "null.")) {
			char buf[30];
			sprintf(buf, "%d", lastMaxStage);
			saveuservalue(userid, "worker.laststage", buf);
		}
	}
	goto start;
}

void
win_loadrec()
{
	FILE *fp;
	int n;
	for (n = 0; n < 20; n++) {
		strcpy(topID[n], "null.");
		topStage[n] = 0;
		topSteps[n] = 99999;
		strcpy(topFROM[n], "unknown.");
		strcpy(prize[n], "NA");
	}
	fp = fopen(WORKERPATH "worker.rec", "r");
	if (fp == NULL) {
		win_saverec();
		return;
	}
	for (n = 0; n < 20; n++)
		fscanf(fp, "%s %d %d %s %s\n",
		       topID[n], &topStage[n], &topSteps[n], topFROM[n],
		       prize[n]);
	fclose(fp);
}

void
win_saverec()
{
	FILE *fp;
	int n;
	fp = fopen(WORKERPATH "worker.rec.new", "w");
	if (!fp)
		return;
	for (n = 0; n < NUMREC; n++) {
		fprintf(fp, "%s %d %d %s %s\n",
			topID[n], topStage[n], topSteps[n], topFROM[n],
			prize[n]);
	}
	fclose(fp);
	rename(WORKERPATH "worker.rec.new", WORKERPATH "worker.rec");
}

void
win_showrec()
{
	int n;
	win_loadrec();
	clear();
	printf("\033[2J\033[44;37m                        --== " MY_BBS_NAME
	       " BBS 推箱子排行榜 ==--                       \r\n\033[m");
	printf("\033[41m 名次       名字          关    总步数            "
	       "来自                    抽奖  \033[m\r\n");
	for (n = 0; n < NUMREC; n++) {
		printf
		    ("\033[1;37m%3d\033[32m%13s\033[0;37m%12d%10d%20s\033[33m%20s\r\n",
		     n + 1, topID[n], topStage[n], topSteps[n], topFROM[n],
		     prize[n]);
	}
	printf("\033[41m                                                  "
	       "                              \033[m\r\n");
	pressanykey();
}

void
win_checkrec()
{
	int n;
	win_loadrec();
	for (n = 0; n <= NUMREC; n++)
		if (!strcmp(topID[n], userid)) {
			if (stage == topStage[n] && steps < topSteps[n]) {
				topSteps[n] = steps;
				strcpy(topFROM[n], fromhost);
				win_sort();
			}
			if (stage > topStage[n]) {
				topStage[n] = stage;
				topSteps[n] = steps;
				strcpy(topFROM[n], fromhost);
				strcpy(prize[n], "未");
				win_sort();
			}
			return;
		}
	if (stage > topStage[NUMREC - 1]
	    || (stage == topStage[NUMREC - 1]
		&& steps < topSteps[NUMREC - 1])) {
		strcpy(topID[NUMREC - 1], userid);
		topStage[NUMREC - 1] = stage;
		topSteps[NUMREC - 1] = steps;
		strsncpy(topFROM[NUMREC - 1], fromhost, sizeof (topFROM[0]));
		strcpy(prize[NUMREC - 1], "未");
		win_sort();
		return;
	}
}

void
win_sort()
{
	int n, n2, tmp;
	char tmpID[NUMREC];
	for (n = 0; n < NUMREC - 1; n++) {
		for (n2 = n + 1; n2 < NUMREC; n2++)
			if (topStage[n] < topStage[n2] ||
			    (topStage[n] == topStage[n2] &&
			     topSteps[n] > topSteps[n2])) {
				strcpy(tmpID, topID[n]);
				strcpy(topID[n], topID[n2]);
				strcpy(topID[n2], tmpID);
				tmp = topStage[n];
				topStage[n] = topStage[n2];
				topStage[n2] = tmp;
				tmp = topSteps[n];
				topSteps[n] = topSteps[n2];
				topSteps[n2] = tmp;
				strcpy(tmpID, topFROM[n]);
				strcpy(topFROM[n], topFROM[n2]);
				strcpy(topFROM[n2], tmpID);
				strcpy(tmpID, prize[n]);
				strcpy(prize[n], prize[n2]);
				strcpy(prize[n2], tmpID);
			}
	}
	win_saverec();
	clear();
	printf("祝贺！您刷新了自己的纪录！\r\n");
	pressanykey();
	win_showrec();
}
