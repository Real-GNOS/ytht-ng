/*
 * 转发头：把 <ght_hash_table.h> 指到仓库内 vendor 的上游副本。
 * 见 third_party/libghthash/README.md（上游 SimonKagstrom/libghthash，MIT）。
 * 以前这来自系统包 libghthash-dev，那个库自 2006 年起就不再更新，
 * 发行版也不再打包，于是改成内置。
 */
#include "../third_party/libghthash/src/ght_hash_table.h"
