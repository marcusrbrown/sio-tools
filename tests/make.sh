#!/bin/sh
# Dry-run builds and tests. Only the unsupported-platform guard runs for real.
set -eu
cd "$(dirname "$0")/.."
make_bin=$(command -v make)
unset MAKEFLAGS MFLAGS MAKELEVEL MAKEFILES GNUMAKEFLAGS ARDUINO_CLI PYTHON
stubs=$(mktemp -d "${TMPDIR:-/tmp}/sio-make.XXXXXXXX")
trap 'rm -rf "$stubs"' EXIT
mkdir "$stubs/Darwin" "$stubs/Linux" "$stubs/cli"
for os in Darwin Linux; do printf '#!/bin/sh\necho %s\n' "$os" >"$stubs/$os/uname"; done
# Make can execute `command -v` directly, and not every host ships it as a program.
printf '#!/bin/sh\ncommand "$@"\n' >"$stubs/Darwin/command"
printf '#!/bin/sh\nexit 1\n' >"$stubs/cli/arduino-cli"
chmod +x "$stubs"/*/*

fail() { echo "FAIL: $*" >&2; exit 1; }
# plan STUB_PATH MAKE_ARGS...: capture the commands Make would run.
plan() {
    path=$1
    shift
    out=$(PATH=$path "$make_bin" -n -B "$@" 2>&1) || fail "make $*: $out"
}
has() { case "$out" in *"$1"*) ;; *) fail "expected '$1' in: $out" ;; esac; }
lacks() { case "$out" in *"$1"*) fail "unexpected '$1' in: $out" ;; esac; }

plan "$stubs/Darwin"; has '-o sio-tools'; lacks 'tests/'
plan "$stubs/Darwin" test; has './build/test-heltec'; has 'sh tests/cli.sh ./sio-tools'
plan "$stubs/Linux" test; has './build/test-heltec'; lacks 'tests/cli.sh'; lacks 'requires macOS'
if out=$(PATH="$stubs/Linux" "$make_bin" test-cli 2>&1); then
    fail 'test-cli succeeded outside macOS'
fi
has 'requires macOS'

python='/opt/my tools/python3'
unittest="-m unittest discover -s tests -p 'test_ps1_*.py'"
for os in Darwin Linux; do
    plan "$stubs/$os" test "PYTHON=$python"
    has './build/test-heltec'; has './build/test-ps1-sector'
    has "PYTHONPATH=tools \"$python\" $unittest"
    plan "$stubs/$os" test-ps1
    has 'tests/ps1_sector.cpp -o build/test-ps1-sector'; has './build/test-ps1-sector'
    has "PYTHONPATH=tools \"python3\" $unittest"
    lacks arduino; lacks '/dev/'; lacks '-o sio-tools'; lacks 'tests/cli.sh'
done

bundled='/Applications/Arduino IDE.app/Contents/Resources/app/lib/backend/resources/arduino-cli'
custom='/opt/my tools/arduino-cli'
plan "$stubs/Linux" firmware; has '"arduino-cli" compile '
plan "$stubs/Darwin" firmware; has "\"$bundled\" compile "
plan "$stubs/cli:$stubs/Darwin" firmware; has '"arduino-cli" compile '
has '--fqbn esp32:esp32:heltec_wifi_lora_32_V3 '
has '--build-path build/heltec_sio '; lacks upload; lacks '-u'
plan "$stubs/cli:$stubs/Darwin" firmware "ARDUINO_CLI=$custom"; has "\"$custom\" compile "
export ARDUINO_CLI="$custom"
plan "$stubs/Darwin" firmware; has "\"$custom\" compile "
