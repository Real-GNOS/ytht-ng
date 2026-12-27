#!/bin/sh
echo
echo "侦测到英文字, 翻查英汉字典..."
echo
echo "请稍候...."
exec /usr/local/bin/cdict $1 > /home/bbs/bbstmpfs/tmp/dict.$2.$4
