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
expected='id=1 port=left lx=128 ly=255 rx=0 ry=127 hat=- buttons=- vendor=0x0
id=2 port=right lx=3 ly=4 rx=1 ry=2 hat=NE buttons=Triangle,Square,L2,R3,DPadUp,DPadLeft vendor=0xa
id=1 port=left lx=128 ly=255 rx=0 ry=127 hat=- buttons=Triangle vendor=0x0
id=2 port=right lx=3 ly=4 rx=1 ry=2 hat=NW buttons=- vendor=0x0'
actual=$(printf '%s\n' "$reports" | "$cli" --stdin) || fail 'could not decode reports'
[ "$actual" = "$expected" ] || fail "unexpected changes: $actual"

raw=$(printf '%s' "$reports" | "$cli" --stdin --raw) || fail 'could not read raw reports'
[ "$raw" = "$reports" ] || fail 'raw capture changed bytes or dropped repeated reports'

# DualShock 2 on the left port, in physical test order.
while read -r name hat bytes; do
    state=$(printf '01 85 93 75 8b %s\n' "$bytes" | "$cli" --stdin) || fail "cannot decode $name"
    case "$state" in
        *" hat=$hat buttons=$name "*) ;;
        *) fail "expected $name, got $state" ;;
    esac
done <<'EOF'
Triangle  - 1f 00 00
Circle    - 2f 00 00
Cross     - 4f 00 00
Square    - 8f 00 00
L1        - 0f 04 00
R1        - 0f 08 00
L2        - 0f 01 00
R2        - 0f 02 00
Select    - 0f 10 00
Start     - 0f 20 00
L3        - 0f 40 00
R3        - 0f 80 00
DPadUp    N 00 00 01
DPadRight E 02 00 02
DPadDown  S 04 00 04
DPadLeft  W 06 00 08
EOF

# In digital mode the D-pad drives X/Y, not the hat.
digital=$(printf '02 80 80 00 80 0f 00 08\n' | "$cli" --stdin)
[ "$digital" = 'id=2 port=right lx=0 ly=128 rx=128 ry=128 hat=- buttons=DPadLeft vendor=0x0' ] ||
    fail "unexpected digital D-pad: $digital"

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

# Inspect the wire bytes without opening the adapter.
for port in left right; do
    case "$port" in left) id=01 ;; right) id=02 ;; esac
    expected="$id 00 00 7f 7f
$id 00 00 00 00"
    pulse=$("$cli" --rumble "$port" --dry-run) || fail "cannot preview $port pulse"
    [ "$pulse" = "$expected" ] || fail "unexpected $port pulse: $pulse"
    stop=$("$cli" --stop "$port" --dry-run) || fail "cannot preview $port stop"
    [ "$stop" = "$id 00 00 00 00" ] || fail "unexpected $port stop: $stop"
done

reject() {
    rc=0
    "$cli" "$@" </dev/null >/dev/null 2>&1 || rc=$?
    [ "$rc" = 2 ] || fail "expected usage error for $* (exit $rc)"
}
reject --rumble
reject --stop
reject --rumble both
reject --stop 0
reject --rumble left --stdin
reject --raw --rumble right
reject --stdin --stop left
reject --rumble left --stop right
reject --rumble right extra
reject --dry-run

# Link the real rumble path against a recorder, not IOKit. Strip the unused USB reader.
if [ "$(uname -s)" = Darwin ]; then
    dir=$(dirname "$0")
    rumble=$(mktemp "${TMPDIR:-/tmp}/sio-rumble.XXXXXXXX")
    trap 'rm -f "$rumble"' EXIT
    cc -std=c11 -Wall -Wextra -Werror -Wl,-dead_strip "$dir/../src/macos.c" "$dir/rumble.c" \
        -framework CoreFoundation -o "$rumble"
    result=$("$rumble" 2>&1) || fail "$result"
    case "$result" in
        *'Rumble failed'*'Stop failed'*'Unexpected HID descriptor'*) ;;
        *) fail "missing rumble diagnostics: $result" ;;
    esac
fi
