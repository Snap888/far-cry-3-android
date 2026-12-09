#!/bin/sh
# Build the host binary and run the lifted game under Xvfb (lavapipe).
# usage: tools/hostgo.sh <logname> [timeout_s] [shot_every_s]
# Writes work/<logname>.log, work/<logname>.png (last screenshot) and, with shot_every_s,
# work/shots/<logname>-NNN.png every N seconds. Extra environment: AC_ENV="K=V K2=V2".
cd "$(dirname "$0")/.."
. ./tools/env.sh
LOG=${1:-hostrun}; T=${2:-300}; EVERY=${3:-0}
GAME_IN_CONT=${AC_GAME_DIR:-/w/ref/game}
mkdir -p work/shots work/user
docker run --rm -u "$(id -u):$(id -g)" -v "$AC_HOST_ROOT:/w" -w /w "$AC_DEV_IMAGE" sh -c "
  ninja -C work/build-host -j6 achost 2>&1 | grep -E 'error|FAILED|ninja: build stopped' | head -20;
  export DISPLAY=:99; Xvfb :99 -screen 0 1280x720x24 >/tmp/xvfb.log 2>&1 & sleep 2;
  export ${AC_ENV:-AC_HOST=1};
  if [ $EVERY -gt 0 ]; then (i=0; while sleep $EVERY; do i=\$((i+1)); import -window root /w/work/shots/$LOG-\$(printf %03d \$i).png 2>/dev/null; cp /w/work/shots/$LOG-\$(printf %03d \$i).png /w/work/$LOG.png 2>/dev/null; done) &
  else (sleep $((T-8)); import -window root /w/work/$LOG.png 2>/dev/null) & fi
  timeout $T work/build-host/achost \"$GAME_IN_CONT/AssassinsCreed_Dx9.exe\" /w/work/${AC_USER:-user} > work/$LOG.log 2>&1; echo \"exit \$?\";
  [ -f /w/work/$LOG.png ] || import -window root /w/work/$LOG.png 2>/dev/null || true"
echo "lines=$(wc -l < work/$LOG.log)"
grep -E "FATAL|fatal|guest state|unimplemented|missing" work/$LOG.log | tail -6 | cut -c1-300
