#!/bin/bash
set -euo pipefail

make duxinstall
mkdir -p bin
gzip -9 -k -f bin/duxinstall
(cd bin && sha256sum duxinstall.gz > duxinstall.gz.sha256)
ls -lh bin/duxinstall bin/duxinstall.gz*
