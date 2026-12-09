# Settings of the developer scripts (tools/dock.sh, hostgo.sh, device.sh, add_extra.sh);
# ./build.sh does not need any of this. Sourced from the repository root. Values come from
# the environment or from work/local.env (not tracked), for example:
#   AC_HOST_ROOT=/path/of/this/checkout/as/the/docker/daemon/sees/it   (default: this directory)
#   AC_GAME_DIR=/path/to/extracted/AssassinsCreed                      (default: /w/ref/game)
#   AC_SERIAL=<adb serial of the test device>
#   AC_SRV=http://<LAN IP>:18080                                       (optional HTTP server for device install)
[ -f work/local.env ] && . ./work/local.env
AC_HOST_ROOT=${AC_HOST_ROOT:-$PWD}
AC_DEV_IMAGE=${AC_DEV_IMAGE:-ac-hostdev:1}
