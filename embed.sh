#!/bin/sh
# Wrap a file in a C++ raw string literal: embed.sh <input> <output>
{ printf 'R"__hyprcyber__('; cat "$1"; printf ')__hyprcyber__"\n'; } > "$2"
