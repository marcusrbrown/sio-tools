#!/bin/sh
set -eu

cli=${1:-./sio-tools}
fail() { echo "FAIL: $*" >&2; exit 1; }

[ -x "$cli" ] || fail "Build $cli before running the tests."
help=$("$cli" --help) || fail '--help failed'
case "$help" in
    *--raw*--stdin*) ;;
    *) fail 'help must explain raw capture and offline input' ;;
esac
if "$cli" --bogus >/dev/null 2>&1; then
    fail 'accepted an unknown option'
fi

# A hat occupies the low nibble of byte 5. Buttons span the next 16 bits.
reports='01 00 7f 80 ff 0f 00 00
02 01 02 03 04 91 81 a9
01 00 7f 80 ff 0f 00 00
02 01 02 03 04 91 81 a9
01 00 7f 80 ff 18 00 00
02 01 02 03 04 07 00 00'
expected='id=1 z=0 rz=127 x=128 y=255 hat=- buttons=- vendor=0x0
id=2 z=1 rz=2 x=3 y=4 hat=NE buttons=1,4,5,12,13,16 vendor=0xa
id=1 z=0 rz=127 x=128 y=255 hat=- buttons=1 vendor=0x0
id=2 z=1 rz=2 x=3 y=4 hat=NW buttons=- vendor=0x0'
actual=$(printf '%s\n' "$reports" | "$cli" --stdin) || fail 'could not decode reports'
[ "$actual" = "$expected" ] || fail "unexpected changes: $actual"

raw=$(printf '%s' "$reports" | "$cli" --stdin --raw) || fail 'could not read raw reports'
[ "$raw" = "$reports" ] || fail 'raw capture changed bytes or dropped repeated reports'

for invalid in '00 00 00 00 00 00 00 00' '03 00 00 00 00 00 00 00' \
    '01 80 80 80 80 0f 00' '01 80 80 80 80 0f 00 00 00' \
    '01 80 zz 80 80 0f 00 00' '01 80 80 80 80 0f 00 0x' ''; do
    if error=$(printf '01 80 80 80 80 0f 00 00\n%s\n' "$invalid" | "$cli" --stdin 2>&1 >/dev/null); then
        fail "accepted invalid input: $invalid"
    fi
    case "$error" in
        *'line 2'*) ;;
        *) fail "missing line number: $error" ;;
    esac
done

# Keep stdout open but read-only so the runtime cannot reuse its descriptor.
if error=$(printf '%s\n' "$reports" | "$cli" --stdin --raw 2>&1 1</dev/null); then
    fail 'reported success after losing the capture output'
fi
case "$error" in
    *'Cannot write reports'*) ;;
    *) fail "missing capture error: $error" ;;
esac
