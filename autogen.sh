#!/bin/sh
# Bootstrap the autotools build system. Run once after a fresh clone,
# then proceed with ./configure && make.
set -e
exec autoreconf -fi
