ytht-ng
=======

`ytht-ng` 是 [lytsing/ytht](https://github.com/lytsing/ytht) 的现代化分叉，负责在现代 Linux 工具链上编译并运行原版一塌糊涂 BBS，同时把源码与数据统一到 UTF-8。原上游已不再保证在现代 Linux 发行版上的编译，这部分维护由本分叉承担。

主要改动：

- GCC 10+ / 现代 autotools 构建修复：`-fno-common`、旧式 `inline`、`configure.ac` 中的 ICU 检测与链接。
- 仓库内文本文件与 BBS 数据文件由 GBK/GB18030 转为 UTF-8；二进制结构 `struct boardheader` 中的中文 `title/type` 字段改为 UTF-8 并在保持 512 字节记录大小的前提下扩宽。
- 终端输出 UTF-8 化：`smth_screen` 单元格改为 Unicode codepoint（含宽字符双列显示），`more` 的行宽计算改为按 UTF-8 显示宽度。
- 交互式编辑器（`src/edit.c`、`src/io.c` 的 `getdata`）使用 libicu (`unicode/utf8.h`、`unicode/uchar.h`) 处理 UTF-8 输入、光标/退格按码点移动、显示宽度与折行；`namecomplete.c` 也会完整消费非 ASCII 输入序列，避免截断半个字符。
- `ythtlib/newconvcode.c` 改用 libicu（`libicui18n` + `libicuuc` + `libicudata`）的转写器实现 UTF-8 简体 ↔ UTF-8 繁体模式转换，已移除原 GB2312/Big5 码表实现；繁体模式不再使用 Big5 编码。
- Kitty 终端协议支持：TTYPE 主动探测、Kitty Keyboard、Kitty Graphics（含文章正文 Unicode placeholder 内联图片）、OSC 72 拖拽与 OSC 5113 文件传输。
- 修复 `show_brdlist` 中 `title` 缓冲区过小导致 glibc fortify 检测到栈溢出崩溃的问题。

构建（以 Debian/Ubuntu 为例，需要 `build-essential autoconf automake libtool libicu-dev`）：

```sh
autoreconf -fi
./configure --with-site=ng      # 按提示回车使用默认值；site/bbsconfig.ng 默认使用当前用户和 $HOME/ytht-ng-run，可按需修改
make -C ythtlib -j4
make -C libythtbbs -j4
make -C src -j4
```

产物 `src/bbs` 为 x86-64 ELF，`ldd src/bbs` 应可见 `libicui18n.so`、`libicuuc.so` 与 `libicudata.so`。安装与初始化按原版流程：`sh Installbbs.sh`，然后在 BBS_HOME 下运行 `local_utl/shminit`。

---

ytht
====

YTHT code source, a Bulletin Board System which supports SSH/telnet, http(s) to access to, fork from http://bbsdev.ytht.net 2008-08-23 version.

原上游 README 曾声称“本项目功能不做增加，仅仅维护能在新的 Linux 发行版本(CentOS、Ubuntu 等)编译通过”，但上游目前已经不再保证现代工具链下的编译。现代构建、UTF-8 中文化及后续功能维护改由 `ytht-ng` 分叉承担。安装使用指南，请参看[wiki页面](https://github.com/lytsing/ytht/wiki)

原来的开发组已经停止维护，有一些分支还在继续着，生活也是一样继续着。

* [天天坛](http://tttan.com/)，由原维护组三大牛之一的 ylsdd　维护，代码未公开。
* [一见如故](https://yjrg.net)，有一个板块叫做[一塌糊涂代码维护中心] (https://yjrg.net/HT/home?B=218)
* [西安交大兵马俑](http://bbs.xjtu.edu.cn/)，也维护自己的[分支](https://github.com/bmybbs/bmybbs)
* [一路BBS](http://www.yilubbs.com/)，他们的代码在放在 [google code](https://code.google.com/p/ythtbbs/)

## OLD README
这个系统是在 FireBird BBS 3.0KCN 版本 上修改来的,现在用于一塌糊涂 BBS.

BBS 域名 为 ytht.net,前IP 为 162.105.31.222
    BBS 系统由一塌糊涂 BBS 的系统维护人员和其它爱好者改写.
    在改写的过程中,主要参考和使用了下列BBS软件

    老农的FB2000的部分代码
    南京大学小百合站的zhch的njuweb 0.9的全部代码
    水木清华BBS的部分代码
    im-httpd, Michael Bacarella
    bftpd, Max-Wilhelm Bruker

还有一些软件,因为本身获得的时候没有注意原作者,所以在这里就不一一列出了,
欢迎原作者随时联系指正.

								ytht.net

