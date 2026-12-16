#!/bin/bash
# Started by eufyctl.cmd: the toolkit's own tools first, then those of Windows.
export HOME=/home/eufy TMPDIR=/home/eufy/.tmp TMP=/home/eufy/.tmp TEMP=/home/eufy/.tmp
system=$(/usr/bin/cygpath -u "${SYSTEMROOT:-C:\\Windows}")
export PATH="/usr/bin:/ucrt64/bin:$system/System32:$system"
here=$(cygpath -u "${BASH_SOURCE[0]}")
toolkit=$(cd "$(dirname "$here")/.." && pwd) || exit 1
if [ "${1:-}" = doctor ]; then exec python3 "$toolkit/installer/eufy_installer.py" doctor; fi
exec python3 "$toolkit/installer/eufyctl.py" "$@"
