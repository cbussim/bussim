#!/bin/sh
# Linux での共有ライブラリ構築（照合試験用）。
# Windows では bussim.vcxproj を使うこと。
set -eu
cd "$(dirname "$0")"
ROOT=../..
cc -std=c99 -Wall -Wextra -O1 -fPIC -shared \
   -I. -I$ROOT/fw-transfer -I$ROOT/fw-engine \
   -o libbussim.so bussim_native.c \
   $ROOT/fw-transfer/seqgen.c $ROOT/fw-transfer/seq_codec.c \
   $ROOT/fw-transfer/table_builder.c $ROOT/fw-transfer/seq_run.c \
   $ROOT/fw-transfer/seq_validate.c \
   $ROOT/fw-engine/engine.c $ROOT/fw-engine/backend_host.c -lm
cc -std=c99 -Wall -Wextra -O1 -I. -o test_bussim test_bussim.c \
   -L. -lbussim -Wl,-rpath,'$ORIGIN'
echo "built: libbussim.so, test_bussim"
