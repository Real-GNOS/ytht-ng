# libghthash（内置副本 / 已 vendor）

ytht-ng 里 `local_utl/bbslogd.c`、`local_utl/bloglogd.c`、`local_utl/newtop10.c`、
`local_utl/finddupid.c` 以及 `nju09` 的 FastCGI 缓存路径都要用通用哈希表
`ght_*`。上游这个库最后一次功能性改动是 2006 年（2011 年从 SVN 导入 GitHub），
系统发行版里基本不再打包，发行版依赖它只会让 `configure` 打一行
`ghthash not found; ... will be skipped` 然后静默少编译几个工具。

因此把源码直接放进仓库，不再依赖系统 `-lghthash`。

## 来源

- 上游：https://github.com/SimonKagstrom/libghthash
- 取用提交：`1ce70bb`（`COPYING: Re-license as MIT`, 2025-01-21）
- 许可证：MIT（见同目录 `COPYING`，Copyright (c) 2001-2024 Simon Kågström）。
  2025 年那次提交之前是 LGPL，现在是 MIT，所以随 GPL 的 ytht-ng 一起分发没有障碍。

## 只做了哪些改动

1. `src/ght_hash_table.h` 来自上游 `src/ght_hash_table.h.in`，只把 autoconf 占位符
   `@INT32_T@` 替换成 `int`（`typedef unsigned int ght_uint32_t;`），
   这样不需要为它单独跑 configure。
2. 其余源码 `src/hash_table.c`、`src/hash_functions.c` 与上游提交逐字节一致。

## 怎么接进构建

- `ythtlib/Makefile.am` 把这两个 `.c` 编进 `libytht.a`，所有链接 `libytht` 的目标
  （`local_utl/*`、`src/bbs` 等）都能直接拿到 `ght_*` 符号。
- 仓库根的 `include/ght_hash_table.h` 是转发头，`#include <ght_hash_table.h>` 仍然照旧写。
- `configure.ac` 删掉了 `AC_CHECK_LIB(ghthash, ght_create, ...)`，改为无条件
  `-DENABLE_GHTHASH`；`nju09` 的 `ENABLE_GHTHASH && ENABLE_FASTCGI` 分支因此只要装了
  libfcgi 就会真正启用。

## 编译现状

用 gcc 11.4 `-O2 -Wall -Wextra` 编上游源码只有 3 处 `-Wsign-compare`
（`hash_table.c` 的 `ght_insert`/`ght_finalize`/`ght_rehash` 里 `int i` 与
`unsigned int i_size` 比较），没有 error；上游自带 `examples/hash_test.c`
（10 万条插入/查询/删除）全部通过。
