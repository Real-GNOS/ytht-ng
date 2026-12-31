/*
 * 上游 src/hash_table.c 里有一句 #include "config.h"（autotools 生成的配置头）。
 * 我们是直接把源码 vendor 进构建的，没有为它单独跑 configure，
 * 所以放一个空的同名头在这里，让那句 include 在源文件目录里就地解析。
 */
#ifndef YTHT_VENDORED_LIBGHTHASH_CONFIG_H
#define YTHT_VENDORED_LIBGHTHASH_CONFIG_H
#endif
