#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# This runner ships inside the clike repo at tests/; the .cl fixtures sit beside
# it, the shared harness tools are vendored under tests/tools/, and the example
# programs are one directory up. CLIKE_BIN defaults to the standalone build
# (./build/clike); callers can override it, e.g. the umbrella points it at
# build/bin/clike over this same corpus.
TESTS_DIR="$SCRIPT_DIR"
EX_DIR="$(cd "$SCRIPT_DIR/../examples" && pwd)"
BUILD_DIR="$SCRIPT_DIR/../build"
CLIKE_BIN="${CLIKE_BIN:-$BUILD_DIR/clike}"
CLIKE_ARGS=(--no-cache)
RUNNER="$TESTS_DIR/tools/run_with_timeout.pl"
TEST_TIMEOUT="${TEST_TIMEOUT:-25}"

USE_TIMEOUT_RUNNER=1
if [ -r /etc/os-release ]; then
    if grep -Eiq '^(ID|ID_LIKE)=.*alpine' /etc/os-release; then
        USE_TIMEOUT_RUNNER=0
    fi
fi

. "$SCRIPT_DIR/tools/harness_utils.sh"
harness_init

run_clike_command() {
    if [ "$USE_TIMEOUT_RUNNER" = "1" ]; then
        perl "$RUNNER" "$TEST_TIMEOUT" "$CLIKE_BIN" "${CLIKE_ARGS[@]}" "$@"
    else
        "$CLIKE_BIN" "${CLIKE_ARGS[@]}" "$@"
    fi
}

shift_mtime() {
    local path="$1"
    local delta="$2"
    python3 - "$path" "$delta" <<'PY'
import os
import sys
import time

path = sys.argv[1]
delta = float(sys.argv[2])
try:
    st = os.stat(path)
except FileNotFoundError:
    sys.exit(1)
now = time.time()
if delta >= 0:
    base = max(st.st_mtime, now)
else:
    base = min(st.st_mtime, now)
target = base + delta
if target < 0:
    target = 0.0
os.utime(path, (target, target))
PY
}

wait_for_ready_file() {
    local ready_file="$1"
    local timeout="$2"
    python3 - "$ready_file" "$timeout" <<'PY'
import os
import sys
import time

path = sys.argv[1]
timeout = float(sys.argv[2])
deadline = time.monotonic() + timeout
while time.monotonic() < deadline:
    if os.path.exists(path):
        sys.exit(0)
    time.sleep(0.05)
sys.exit(1)
PY
}

stop_server() {
    local pid="$1"
    if [ -z "$pid" ]; then
        return
    fi
    if ! kill -0 "$pid" 2>/dev/null; then
        wait "$pid" 2>/dev/null || true
        return
    fi
    kill "$pid" 2>/dev/null || true
    for _ in {1..20}; do
        if ! kill -0 "$pid" 2>/dev/null; then
            wait "$pid" 2>/dev/null || true
            return
        fi
        if ps -p "$pid" -o stat= 2>/dev/null | grep -q '^Z'; then
            wait "$pid" 2>/dev/null || true
            return
        fi
        sleep 0.05
    done
    kill -9 "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
}

strip_ansi_inplace() {
    local path="$1"
    perl -pe 's/\e\[[0-9;?]*[ -\/]*[@-~]|\e\][^\a]*(?:\a|\e\\)//g' "$path" > "$path.clean"
    mv "$path.clean" "$path"
}

normalise_clike_stdout() {
    strip_ansi_inplace "$1"
}

normalise_clike_stderr() {
    strip_ansi_inplace "$1"
    perl -0 -pe 's/^Compilation successful.*\n//m; s/^Loaded cached bytecode.*\n//m' "$1" > "$1.clean"
    mv "$1.clean" "$1"
    head -n 2 "$1" > "$1.trim"
    mv "$1.trim" "$1"
}

has_ext_builtin_category() {
    local binary="$1"
    local category="$2"
    set +e
    "$binary" --dump-ext-builtins | grep -Ei "^category[[:space:]]+${category}$" >/dev/null
    local status=$?
    set -e
    return $status
}

# Curl-based networking (httpsession/httprequest/dnslookup/sockets) is not an
# ext-builtin category, so it cannot be detected from --dump-ext-builtins. Probe
# it at runtime instead: a build without libcurl keeps the symbols but the stub
# prints "this build omits libcurl-based networking" and exits non-zero. Returns
# 0 when networking is compiled in. The data: URL fixtures (HttpFetchDataURL,
# UnicodeBuiltinText) need this even though they make no real network request.
has_network_support() {
    local binary="$1"
    local probe_src probe_out
    probe_src=$(mktemp "${TMPDIR:-/tmp}/clike_netprobe.XXXXXX.cl")
    printf 'int main() {\n    int s = httpsession();\n    return s < 0 ? 1 : 0;\n}\n' > "$probe_src"
    set +e
    probe_out=$("$binary" --no-cache "$probe_src" 2>&1)
    set -e
    rm -f "$probe_src"
    case "$probe_out" in
        *"omits libcurl-based networking"*) return 1 ;;
        *) return 0 ;;
    esac
}

run_clike_ext_builtin_dump() {
    local label="$1"
    local tmp_out tmp_err
    tmp_out=$(mktemp)
    tmp_err=$(mktemp)

    set +e
    "$CLIKE_BIN" --dump-ext-builtins >"$tmp_out" 2>"$tmp_err"
    local status=$?
    set -e

    if [ $status -ne 0 ]; then
        printf 'clike --dump-ext-builtins exited with %d for %s\n' "$status" "$label"
        if [ -s "$tmp_err" ]; then
            printf 'stderr:\n%s\n' "$(cat "$tmp_err")"
        fi
        rm -f "$tmp_out" "$tmp_err"
        return 1
    fi

    if [ -s "$tmp_err" ]; then
        printf 'clike --dump-ext-builtins produced stderr for %s:\n%s\n' "$label" "$(cat "$tmp_err")"
        rm -f "$tmp_out" "$tmp_err"
        return 1
    fi

    if ! python3 - "$tmp_out" <<'PY'
import sys

path = sys.argv[1]
seen = set()
groups = {}
DEFAULT_GROUP = 'default'
with open(path, 'r', encoding='utf-8') as fh:
    for idx, raw_line in enumerate(fh, 1):
        line = raw_line.rstrip('\n')
        if not line:
            continue
        parts = line.split()
        if not parts:
            continue
        tag = parts[0]
        if tag == 'category':
            if len(parts) != 2:
                print(f"Invalid category line {idx}: {raw_line.rstrip()}", file=sys.stderr)
                sys.exit(1)
            seen.add(parts[1])
            groups.setdefault(parts[1], set())
        elif tag == 'group':
            if len(parts) != 3:
                print(f"Invalid group line {idx}: {raw_line.rstrip()}", file=sys.stderr)
                sys.exit(1)
            if parts[1] not in seen:
                print(f"Group references unknown category on line {idx}: {raw_line.rstrip()}", file=sys.stderr)
                sys.exit(1)
            groups.setdefault(parts[1], set()).add(parts[2])
        elif tag == 'function':
            if len(parts) != 4:
                print(f"Invalid function line {idx}: {raw_line.rstrip()}", file=sys.stderr)
                sys.exit(1)
            category, group = parts[1], parts[2]
            if category not in seen:
                print(f"Function references unknown category on line {idx}: {raw_line.rstrip()}", file=sys.stderr)
                sys.exit(1)
            if group != DEFAULT_GROUP and group not in groups.get(category, set()):
                print(f"Function references unknown group on line {idx}: {raw_line.rstrip()}", file=sys.stderr)
                sys.exit(1)
        else:
            print(f"Unknown directive on line {idx}: {raw_line.rstrip()}", file=sys.stderr)
            sys.exit(1)
sys.exit(0)
PY
    then
        printf 'clike --dump-ext-builtins emitted unexpected directives for %s\n' "$label"
        printf '%s\n' "$(cat "$tmp_out")"
        rm -f "$tmp_out" "$tmp_err"
        return 1
    fi

    rm -f "$tmp_out" "$tmp_err"
    return 0
}

clike_cli_version() {
    local tmp_out tmp_err
    tmp_out=$(mktemp)
    tmp_err=$(mktemp)

    set +e
    "$CLIKE_BIN" -v >"$tmp_out" 2>"$tmp_err"
    local status=$?
    set -e

    local issues=()
    if [ $status -ne 0 ]; then
        issues+=("clike -v exited with $status")
    fi
    if [ -s "$tmp_err" ]; then
        issues+=("clike -v wrote to stderr:\n$(cat "$tmp_err")")
    fi
    if ! grep -q "latest tag:" "$tmp_out"; then
        issues+=("clike -v stdout missing 'latest tag:' line:\n$(cat "$tmp_out")")
    fi

    rm -f "$tmp_out" "$tmp_err"

    if [ ${#issues[@]} -eq 0 ]; then
        return 0
    fi

    printf '%s\n' "${issues[@]}"
    return 1
}

clike_cli_dump_ast_json() {
    local fixture="$SCRIPT_DIR/tools/fixtures/cli_clike.cl"
    if [ ! -f "$fixture" ]; then
        printf 'Clike CLI fixture missing at %s\n' "$fixture"
        return 1
    fi

    local tmp_out tmp_err
    tmp_out=$(mktemp)
    tmp_err=$(mktemp)

    set +e
    "$CLIKE_BIN" --no-cache --dump-ast-json "$fixture" >"$tmp_out" 2>"$tmp_err"
    local status=$?
    set -e

    local issues=()
    if [ $status -ne 0 ]; then
        issues+=("clike --dump-ast-json exited with $status")
    fi
    if ! grep -q "Dumping AST" "$tmp_err"; then
        issues+=("stderr missing 'Dumping AST' banner:\n$(cat "$tmp_err")")
    fi
    if ! grep -q '"node_type"' "$tmp_out"; then
        issues+=("stdout missing node_type entries:\n$(cat "$tmp_out")")
    fi

    rm -f "$tmp_out" "$tmp_err"

    if [ ${#issues[@]} -eq 0 ]; then
        return 0
    fi

    printf '%s\n' "${issues[@]}"
    return 1
}

clike_cli_vm_trace() {
    local fixture="$SCRIPT_DIR/tools/fixtures/cli_clike.cl"
    if [ ! -f "$fixture" ]; then
        printf 'Clike CLI fixture missing at %s\n' "$fixture"
        return 1
    fi

    local tmp_out tmp_err
    tmp_out=$(mktemp)
    tmp_err=$(mktemp)

    set +e
    "$CLIKE_BIN" --no-cache --vm-trace-head=3 "$fixture" >"$tmp_out" 2>"$tmp_err"
    local status=$?
    set -e

    local issues=()
    if [ $status -ne 0 ]; then
        issues+=("clike --vm-trace-head exited with $status")
    fi
    if ! grep -q "[VM-TRACE]" "$tmp_err"; then
        issues+=("stderr missing [VM-TRACE] entries:\n$(cat "$tmp_err")")
    fi

    rm -f "$tmp_out" "$tmp_err"

    if [ ${#issues[@]} -eq 0 ]; then
        return 0
    fi

    printf '%s\n' "${issues[@]}"
    return 1
}

run_clike_fixture() {
    local test_name="$1"
    local src="$TESTS_DIR/$test_name.cl"
    local input_file="$TESTS_DIR/$test_name.in"
    local stdout_expect="$TESTS_DIR/$test_name.out"
    local stderr_expect="$TESTS_DIR/$test_name.err"
    local disasm_expect="$TESTS_DIR/$test_name.disasm"
    local sqlite_marker="$TESTS_DIR/$test_name.sqlite"
    local net_marker="$TESTS_DIR/$test_name.net"

    local details=()
    local status="PASS"

    if [ "$test_name" = "graphics" ]; then
        if [ "$CLIKE_GRAPHICS_AVAILABLE" -ne 1 ]; then
            harness_report SKIP "clike_${test_name}" "CLike fixture $test_name" "Graphics builtins unavailable"
            return
        fi
        if [ "${RUN_SDL:-0}" != "1" ] && [ "${SDL_VIDEODRIVER:-}" = "dummy" ]; then
            harness_report SKIP "clike_${test_name}" "CLike fixture $test_name" "SDL disabled"
            return
        fi
    fi

    # These fixtures use the networking builtins (httpsession/dnslookup via
    # in-memory data: URLs, a loopback socket), so they have no .net server marker,
    # yet a build without libcurl cannot run them. UnicodeBuiltinText additionally
    # uses the SQLite builtins. Gate them on the detected capabilities so a minimal
    # build skips cleanly while a full build still runs them.
    case "$test_name" in
        HttpFetchDataURL|SocketSetBlocking)
            if [ "$CLIKE_NET_AVAILABLE" -ne 1 ]; then
                harness_report SKIP "clike_${test_name}" "CLike fixture $test_name" "libcurl networking unavailable"
                return
            fi
            ;;
    esac
    if [ "$test_name" = "UnicodeBuiltinText" ]; then
        if [ "$CLIKE_NET_AVAILABLE" -ne 1 ]; then
            harness_report SKIP "clike_${test_name}" "CLike fixture $test_name" "libcurl networking unavailable"
            return
        fi
        if [ "$CLIKE_SQLITE_AVAILABLE" -ne 1 ]; then
            harness_report SKIP "clike_${test_name}" "CLike fixture $test_name" "SQLite builtins disabled"
            return
        fi
    fi

    if [ -f "$sqlite_marker" ] && [ "$CLIKE_SQLITE_AVAILABLE" -ne 1 ]; then
        harness_report SKIP "clike_${test_name}" "CLike fixture $test_name" "SQLite builtins disabled"
        return
    fi

    if [ -f "$net_marker" ] && [ "${RUN_NET_TESTS:-0}" != "1" ]; then
        harness_report SKIP "clike_${test_name}" "CLike fixture $test_name" "Network tests disabled (set RUN_NET_TESTS=1)"
        return
    fi

    local actual_out=$(mktemp)
    local actual_err=$(mktemp)

    if [ -f "$disasm_expect" ]; then
        local disasm_stderr=$(mktemp)
        # clike prints the disassembly banner as "<parent_dir>/<file>"; the
        # checked-in .disasm fixtures were captured with the source under a
        # "clike/" directory. We run from $STAGE_DIR (set below), which exposes a
        # "clike" path pointing at $TESTS_DIR, so reference the source through it
        # to reproduce the exact "clike/<name>.cl" banner the fixtures expect.
        set +e
        run_clike_command --dump-bytecode-only "clike/$test_name.cl" > /dev/null 2> "$disasm_stderr"
        local disasm_status=$?
        set -e
        strip_ansi_inplace "$disasm_stderr"
        perl -0 -pe 's/^Compilation successful.*\n//m; s/^Loaded cached bytecode.*\n//m' "$disasm_stderr" > "$disasm_stderr.clean"
        mv "$disasm_stderr.clean" "$disasm_stderr"
        rel_src="clike/$test_name.cl"
        sed -i.bak "s|$src|$rel_src|" "$disasm_stderr" 2>/dev/null || true
        rm -f "$disasm_stderr.bak"
        if [ $disasm_status -ne 0 ]; then
            status="FAIL"
            details+=("Disassembly exited with status $disasm_status")
            if [ -s "$disasm_stderr" ]; then
                details+=("Disassembly stderr:
$(cat "$disasm_stderr")")
            fi
        else
            set +e
            diff_output=$(diff -u "$disasm_expect" "$disasm_stderr")
            local diff_status=$?
            set -e
            if [ $diff_status -ne 0 ]; then
                status="FAIL"
                if [ $diff_status -eq 1 ]; then
                    details+=("Disassembly mismatch:
$diff_output")
                else
                    details+=("Disassembly diff failed with status $diff_status")
                fi
            fi
        fi
        rm -f "$disasm_stderr"
    fi

    local server_pid=""
    local server_ready_file=""
    local prev_http_port=""
    local had_prev_http_port=0

    if [ "${CLIKE_HTTP_TEST_PORT+x}" = x ]; then
        prev_http_port="$CLIKE_HTTP_TEST_PORT"
        had_prev_http_port=1
    fi

    if [ "$status" = "PASS" ] && [ -f "$net_marker" ] && [ "${RUN_NET_TESTS:-0}" = "1" ]; then
        local server_script="$TESTS_DIR/$test_name.net"
        if [ -s "$server_script" ]; then
            server_ready_file=$(mktemp)
            rm -f "$server_ready_file"
            PSCAL_NET_READY_FILE="$server_ready_file" python3 "$server_script" &
            server_pid=$!
            disown "$server_pid" 2>/dev/null || true
            if ! wait_for_ready_file "$server_ready_file" 5; then
                status="FAIL"
                details+=("Failed to start helper server for $test_name (script $server_script)")
                if [ -n "$server_pid" ]; then
                    stop_server "$server_pid"
                    server_pid=""
                fi
            elif [ -f "$server_ready_file" ]; then
                while IFS='=' read -r key value; do
                    if [ "$key" = "PORT" ] && [ -n "$value" ]; then
                        CLIKE_HTTP_TEST_PORT="$value"
                        export CLIKE_HTTP_TEST_PORT
                    fi
                done < "$server_ready_file"
            fi
        fi
    fi

    if [ "$status" = "PASS" ]; then
        set +e
        if [ -f "$input_file" ]; then
            run_clike_command "$src" < "$input_file" > "$actual_out" 2> "$actual_err"
        else
            run_clike_command "$src" > "$actual_out" 2> "$actual_err"
        fi
        local run_status=$?
        set -e

        normalise_clike_stdout "$actual_out"
        normalise_clike_stderr "$actual_err"

        if [ -f "$stdout_expect" ]; then
            set +e
            diff_output=$(diff -u "$stdout_expect" "$actual_out")
            local diff_status=$?
            set -e
            if [ $diff_status -ne 0 ]; then
                status="FAIL"
                if [ $diff_status -eq 1 ]; then
                    details+=("stdout mismatch:
$diff_output")
                else
                    details+=("diff on stdout failed with status $diff_status")
                fi
            fi
        else
            if [ -s "$actual_out" ] && [ ! -f "$stderr_expect" ]; then
                status="FAIL"
                details+=("Unexpected stdout:
$(cat "$actual_out")")
            fi
        fi

        if [ -f "$stderr_expect" ]; then
            set +e
            diff_output=$(diff -u "$stderr_expect" "$actual_err")
            local diff_status=$?
            set -e
            if [ $diff_status -ne 0 ]; then
                status="FAIL"
                if [ $diff_status -eq 1 ]; then
                    details+=("stderr mismatch:
$diff_output")
                else
                    details+=("diff on stderr failed with status $diff_status")
                fi
            fi
            if [ $run_status -eq 0 ] && [ "$status" = "PASS" ]; then
                status="FAIL"
                details+=("Expected non-zero exit but got $run_status")
            fi
        else
            if [ $run_status -ne 0 ]; then
                status="FAIL"
                details+=("clike run exited with $run_status")
                if [ -s "$actual_err" ]; then
                    details+=("stderr:
$(cat "$actual_err")")
                fi
            elif [ -s "$actual_err" ]; then
                status="FAIL"
                details+=("Unexpected stderr:
$(cat "$actual_err")")
            fi
        fi
    fi

    if [ -n "$server_pid" ]; then
        stop_server "$server_pid"
    fi
    if [ "$had_prev_http_port" -eq 1 ]; then
        CLIKE_HTTP_TEST_PORT="$prev_http_port"
        export CLIKE_HTTP_TEST_PORT
    else
        unset CLIKE_HTTP_TEST_PORT
    fi
    if [ -n "$server_ready_file" ]; then
        rm -f "$server_ready_file"
    fi

    rm -f "$actual_out" "$actual_err"

    if [ "$status" = "PASS" ]; then
        harness_report PASS "clike_${test_name}" "CLike fixture $test_name"
    else
        harness_report FAIL "clike_${test_name}" "CLike fixture $test_name" "${details[@]}"
    fi
}

clike_cache_reuse_test() {
    local tmp_home src_dir
    tmp_home=$(mktemp -d)
    src_dir=$(mktemp -d)
    cat > "$src_dir/CacheTest.cl" <<'EOF'
int main() {
    printf("first\n");
    return 0;
}
EOF
    shift_mtime "$src_dir/CacheTest.cl" -5

    set +e
    (cd "$src_dir" && HOME="$tmp_home" "$CLIKE_BIN" --verbose CacheTest.cl > "$tmp_home/out1" 2> "$tmp_home/err1")
    local status1=$?
    set -e

    local issues=()
    if [ $status1 -ne 0 ]; then
        issues+=("Initial compile exited with $status1")
    elif ! grep -q 'first' "$tmp_home/out1"; then
        issues+=("Initial compile missing expected stdout")
    else
        set +e
        (cd "$src_dir" && HOME="$tmp_home" "$CLIKE_BIN" --verbose CacheTest.cl > "$tmp_home/out2" 2> "$tmp_home/err2")
        local status2=$?
        set -e
        if [ $status2 -ne 0 ]; then
            issues+=("Cached compile exited with $status2")
        elif ! grep -q 'Loaded cached bytecode' "$tmp_home/err2"; then
            issues+=("Expected cached bytecode notice missing")
        fi
    fi

    rm -rf "$tmp_home" "$src_dir"

    if [ ${#issues[@]} -eq 0 ]; then
        return 0
    fi

    printf '%s\n' "${issues[@]}"
    return 1
}

# --emit-bytecode writes a .pbc that pscalvm runs, and the same chunk is reused
# from the bytecode cache. The program covers what used to break both: mstream,
# str and struct locals (constants the cache's codec could not encode), builtins that
# clike registered with a different kind than pscal-core (mstreamfree,
# mstreamappendbyte, getdate), a void call in a loop (the load-time verifier's
# call model), and mstreamloadfromfile used as a value.
clike_emit_bytecode_roundtrip_test() {
    local pscalvm_bin="$1"
    local tmp_home src_dir
    tmp_home=$(mktemp -d)
    src_dir=$(mktemp -d)
    printf 'hello' > "$src_dir/data.txt"
    cat > "$src_dir/EmitRoundTrip.cl" <<'EOF'
struct Span { int lo; int hi; };
int total = 0;
void add(int v) { total = total + v; }

int sumTo(int n) {
    for (int i = 1; i <= n; i = i + 1) add(i);
    return total;
}

int main() {
    mstream ms = mstreamcreate();
    str content = "";
    struct Span sp;
    int y, mo, d, dow;
    if (!mstreamloadfromfile(&ms, "data.txt")) { printf("load failed\n"); return 1; }
    content = mstreambuffer(ms);
    mstreamappendbyte(ms, 33);
    mstreamfree(&ms);
    getdate(&y, &mo, &d, &dow);
    sp.lo = 2;
    sp.hi = 3;
    printf("%s %d %d %d\n", content, sumTo(4), y > 2000, sp.lo + sp.hi);
    return 0;
}
EOF
    shift_mtime "$src_dir/EmitRoundTrip.cl" -5
    local expected="hello 10 1 5"
    local issues=()

    set +e
    (cd "$src_dir" && "$CLIKE_BIN" --emit-bytecode EmitRoundTrip.pbc EmitRoundTrip.cl > "$tmp_home/emit.out" 2>&1)
    local emit_status=$?
    local vm_out=""
    local vm_status=0
    if [ $emit_status -eq 0 ]; then
        vm_out=$(cd "$src_dir" && "$pscalvm_bin" EmitRoundTrip.pbc 2>&1)
        vm_status=$?
    fi
    local run1 run2
    run1=$(cd "$src_dir" && HOME="$tmp_home" "$CLIKE_BIN" --verbose EmitRoundTrip.cl 2>&1)
    run2=$(cd "$src_dir" && HOME="$tmp_home" "$CLIKE_BIN" --verbose EmitRoundTrip.cl 2>&1)
    set -e

    if [ $emit_status -ne 0 ]; then
        issues+=("--emit-bytecode exited with $emit_status:\n$(cat "$tmp_home/emit.out")")
    elif [ $vm_status -ne 0 ] || [ "$vm_out" != "$expected" ]; then
        issues+=("pscalvm on the emitted .pbc (status $vm_status) printed:\n$vm_out")
    fi
    if ! printf '%s\n' "$run1" | grep -qx "$expected"; then
        issues+=("clike run printed:\n$run1")
    fi
    if ! printf '%s\n' "$run2" | grep -q 'Loaded cached bytecode' ||
       ! printf '%s\n' "$run2" | grep -qx "$expected"; then
        issues+=("second run did not reuse the cached bytecode:\n$run2")
    fi

    rm -rf "$tmp_home" "$src_dir"

    if [ ${#issues[@]} -eq 0 ]; then
        return 0
    fi

    printf '%b\n' "${issues[@]}"
    return 1
}

# A cached program is compiled again when a file it includes or imports has changed.
clike_cache_changed_file_test() {
    local top_dir src_dir line out
    top_dir=$(mktemp -d) && [ -n "$top_dir" ] || return 1
    local issues=()
    for line in '#include "part.cl"' '#import "part.cl"' 'import "part.cl";'; do
        # A new folder each time, so there is nothing to empty: a removal of "$dir"/* with no $dir is one of the whole disk.
        src_dir=$(mktemp -d "$top_dir/XXXXXX") || return 1
        printf 'int part() { return 1; }\n' > "$src_dir/part.cl"
        printf '%s\nint main() { printf("%%d\\n", part()); return 0; }\n' "$line" > "$src_dir/main.cl"
        shift_mtime "$src_dir/part.cl" -20
        shift_mtime "$src_dir/main.cl" -20
        out=$(cd "$src_dir" && HOME="$src_dir" "$CLIKE_BIN" main.cl 2>&1; HOME="$src_dir" "$CLIKE_BIN" main.cl 2>&1) || true
        printf 'int part() { return 2; }\n' > "$src_dir/part.cl"
        shift_mtime "$src_dir/part.cl" -10
        out="$out $(cd "$src_dir" && HOME="$src_dir" "$CLIKE_BIN" main.cl 2>&1)" || true
        out=$(printf '%s' "$out" | tr '\n' ' ')
        if [ "$out" != "1 1 2" ]; then
            issues+=("$line: expected 1 1 2, got $out")
        fi
    done
    rm -rf "$top_dir"
    if [ ${#issues[@]} -eq 0 ]; then
        return 0
    fi
    printf '%s\n' "${issues[@]}"
    return 1
}

clike_cache_binary_staleness_test() {
    local tmp_home src_dir
    tmp_home=$(mktemp -d)
    src_dir=$(mktemp -d)
    # A copy: the time of the binary itself matters to every suite that runs beside this one.
    local binary="$tmp_home/clike"
    cp -p "$CLIKE_BIN" "$binary"
    cat > "$src_dir/BinaryTest.cl" <<'EOF'
int main() {
    printf("first\n");
    return 0;
}
EOF
    shift_mtime "$src_dir/BinaryTest.cl" -5

    set +e
    (cd "$src_dir" && HOME="$tmp_home" "$binary" --verbose BinaryTest.cl > "$tmp_home/out1" 2> "$tmp_home/err1")
    local status1=$?
    set -e

    local issues=()
    if [ $status1 -ne 0 ]; then
        issues+=("Initial compile exited with $status1")
    elif ! grep -q 'first' "$tmp_home/out1"; then
        issues+=("Initial compile missing expected stdout")
    else
        shift_mtime "$binary" 5
        set +e
        (cd "$src_dir" && HOME="$tmp_home" "$binary" --verbose BinaryTest.cl > "$tmp_home/out2" 2> "$tmp_home/err2")
        local status2=$?
        set -e
        if [ $status2 -ne 0 ]; then
            issues+=("Recompile after binary touch exited with $status2")
        elif grep -q 'Loaded cached bytecode' "$tmp_home/err2"; then
            issues+=("Cache should have been invalidated after binary change")
        fi
    fi

    rm -rf "$tmp_home" "$src_dir"

    if [ ${#issues[@]} -eq 0 ]; then
        return 0
    fi

    printf '%s\n' "${issues[@]}"
    return 1
}

if grep -q '^SDL:BOOL=ON$' "$BUILD_DIR/CMakeCache.txt" 2>/dev/null; then
    if [ "${RUN_SDL:-0}" != "1" ]; then
        export SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-dummy}
        export SDL_AUDIODRIVER=${SDL_AUDIODRIVER:-dummy}
    fi
fi

if [ ! -x "$CLIKE_BIN" ]; then
    echo "clike binary not found at $CLIKE_BIN" >&2
    echo "build it first: cmake -S . -B build && cmake --build build -j" >&2
    exit 1
fi

TEST_HOME=$(mktemp -d)
export HOME="$TEST_HOME"

# A few fixtures bake in paths relative to the umbrella repo root: ImportSimple.cl
# imports "Tests/clike/imports/ImportsHelper.cl", YyjsonBuiltinTest.cl reads
# "Tests/data/yyjson_sample.json", and MStreamWords.cl reads "etc/words". The
# disassembly banner is also derived from the source's parent directory name.
# Stage a small directory that re-creates just those paths (as symlinks into the
# vendored corpus) and run from there so the fixtures resolve unchanged.
STAGE_DIR=$(mktemp -d)
mkdir -p "$STAGE_DIR/Tests"
ln -s "$TESTS_DIR" "$STAGE_DIR/clike"
ln -s "$TESTS_DIR" "$STAGE_DIR/Tests/clike"
ln -s "$TESTS_DIR/data" "$STAGE_DIR/Tests/data"
ln -s "$TESTS_DIR/etc" "$STAGE_DIR/etc"
trap 'rm -rf "$TEST_HOME" "$STAGE_DIR"' EXIT

cd "$STAGE_DIR"

if details=$(run_clike_ext_builtin_dump clike); then
    harness_report PASS "clike_ext_builtin_dump" "clike --dump-ext-builtins validates structure"
else
    harness_report FAIL "clike_ext_builtin_dump" "clike --dump-ext-builtins validates structure" "$details"
fi

if details=$(clike_cli_version); then
    harness_report PASS "clike_cli_version" "clike -v reports latest tag"
else
    harness_report FAIL "clike_cli_version" "clike -v reports latest tag" "$details"
fi

if details=$(clike_cli_dump_ast_json); then
    harness_report PASS "clike_cli_dump_ast_json" "clike --dump-ast-json emits JSON"
else
    harness_report FAIL "clike_cli_dump_ast_json" "clike --dump-ast-json emits JSON" "$details"
fi

if details=$(clike_cli_vm_trace); then
    harness_report PASS "clike_cli_vm_trace" "clike --vm-trace-head produces trace"
else
    harness_report FAIL "clike_cli_vm_trace" "clike --vm-trace-head produces trace" "$details"
fi

if has_ext_builtin_category "$CLIKE_BIN" sqlite; then
    CLIKE_SQLITE_AVAILABLE=1
else
    CLIKE_SQLITE_AVAILABLE=0
fi

if has_ext_builtin_category "$CLIKE_BIN" graphics; then
    CLIKE_GRAPHICS_AVAILABLE=1
else
    CLIKE_GRAPHICS_AVAILABLE=0
fi

if has_network_support "$CLIKE_BIN"; then
    CLIKE_NET_AVAILABLE=1
else
    CLIKE_NET_AVAILABLE=0
fi

shopt -s nullglob
for src in "$TESTS_DIR"/*.cl; do
    test_name=$(basename "$src" .cl)
    run_clike_fixture "$test_name"
done
shopt -u nullglob

# Programs with what they write or how they are refused, one text file each. CLIKE_C_WAYS=vm,cache,native,build
# runs them translated to C as well, which needs a C compiler and more time. Those about numbers always are,
# unless this clike says that it can't (one built from this repository alone).
clike_translates() {
    local dir out
    dir=$(mktemp -d) || return 1
    printf 'int main() { return 0; }\n' > "$dir/a.cl"
    out=$(HOME="$dir" "$CLIKE_BIN" --native "$dir/a.cl" 2>&1)
    rm -rf "$dir"
    [ -z "$out" ]
}
number_ways=vm,cache,bundle
if clike_translates; then number_ways=vm,cache,bundle,native; fi
for programs in c_programs c_language c_files c_refused c_numbers; do
    description="The programs of $programs.txt behave as recorded"
    ways="${CLIKE_C_WAYS:-vm,cache,bundle}"
    [ "$programs" != c_numbers ] || ways="${CLIKE_C_WAYS:-$number_ways}"
    if details=$(python3 "$TESTS_DIR/tools/c_programs.py" "$CLIKE_BIN" "$TESTS_DIR/$programs.txt" \
                         --ways "$ways" 2>&1); then
        harness_report PASS "clike_$programs" "$description"
    else
        harness_report FAIL "clike_$programs" "$description" "$details"
    fi
done

if details=$(clike_cache_changed_file_test); then
    harness_report PASS "clike_cache_changed_file" "A changed included or imported file is compiled again"
else
    harness_report FAIL "clike_cache_changed_file" "A changed included or imported file is compiled again" "$details"
fi

if details=$(clike_cache_reuse_test); then
    harness_report PASS "clike_cache_reuse" "Cache reuse surfaces bytecode reuse notice"
else
    harness_report FAIL "clike_cache_reuse" "Cache reuse surfaces bytecode reuse notice" "$details"
fi

# Ahead of the staleness test, which pushes the clike binary's mtime into the
# future and so makes any cache entry written in the next few seconds stale.
CLIKE_PSCALVM_BIN="${PSCALVM_BIN:-$(dirname "$CLIKE_BIN")/pscalvm}"
if [ ! -x "$CLIKE_PSCALVM_BIN" ]; then
    harness_report SKIP "clike_emit_bytecode_roundtrip" "--emit-bytecode .pbc runs under pscalvm and caches" "pscalvm not found (set PSCALVM_BIN)"
elif details=$(clike_emit_bytecode_roundtrip_test "$CLIKE_PSCALVM_BIN"); then
    harness_report PASS "clike_emit_bytecode_roundtrip" "--emit-bytecode .pbc runs under pscalvm and caches"
else
    harness_report FAIL "clike_emit_bytecode_roundtrip" "--emit-bytecode .pbc runs under pscalvm and caches" "$details"
fi

# clike --bundle writes the program as one executable: this binary with the
# program's bytecode after it. The copy runs from another directory with no
# source, takes every word as a parameter (options too), exits with exit()'s status,
# and coerces an int argument for a double parameter as a compiled run does.
# Not in an iOS build, where --bundle is refused.
clike_bundle_test() {
    local work rc=0 out expected bundle_err
    work=$(mktemp -d)
    mkdir -p "$work/src" "$work/elsewhere"
    cat > "$work/src/bundled.cl" <<'CL'
void show(double x) { printf("%.1f\n", x); }
int twice(int n) { return n * 2; }
int main() {
    int i;
    printf("params %d\n", paramcount());
    for (i = 1; i <= paramcount(); i++) printf("[%s]\n", paramstr(i));
    printf("%d\n", twice(21));
    show(2);
    if (paramcount() > 0 && strcmp(paramstr(1), "stop") == 0) exit(3);
    return 0;
}
CL
    if ! bundle_err=$(cd "$work/src" && "$CLIKE_BIN" --bundle bundled.cl -o "$work/bundled" 2>&1); then
        rm -rf "$work"
        if printf '%s' "$bundle_err" | grep -q 'not available in the iOS app'; then
            echo "SKIP"
            return 0
        fi
        printf 'clike --bundle failed: %s\n' "$bundle_err"
        return 1
    fi
    mv "$work/bundled" "$work/elsewhere/copy"
    rm -rf "$work/src"
    out=$(cd "$work/elsewhere" && ./copy -v "two words" 2>&1) || rc=$?
    expected=$'params 2\n[-v]\n[two words]\n42\n2.0'
    local issues=()
    if [ "$rc" -ne 0 ] || [ "$out" != "$expected" ]; then
        issues+=("exit $rc, output:\n$out")
    fi
    rc=0
    (cd "$work/elsewhere" && ./copy stop >/dev/null 2>&1) || rc=$?
    if [ "$rc" -ne 3 ]; then
        issues+=("exit(3) gave exit $rc")
    fi
    rm -rf "$work"
    if [ ${#issues[@]} -ne 0 ]; then
        printf '%b\n' "${issues[@]}"
        return 1
    fi
}

if ! details=$(clike_bundle_test); then
    harness_report FAIL "clike_bundle" "clike --bundle writes a program that runs as one file" "$details"
elif [ "$details" = "SKIP" ]; then
    harness_report SKIP "clike_bundle" "clike --bundle writes a program that runs as one file" "--bundle is not available in this build"
else
    harness_report PASS "clike_bundle" "clike --bundle writes a program that runs as one file"
fi


# The binary finds <dir above it>/lib/clike, from any directory. Only for this
# repo's own build: the umbrella's iOS flavour maps host paths.
clike_module_beside_binary_test() {
    local prefix work out rc=0
    prefix=$(mktemp -d)
    work=$(mktemp -d)
    mkdir -p "$prefix/bin" "$prefix/lib/clike"
    cp "$CLIKE_BIN" "$prefix/bin/clike"
    cat > "$prefix/lib/clike/beside_module.cl" <<'EOF'
int besideValue() { return 42; }
EOF
    cat > "$work/main.cl" <<'EOF'
import "beside_module.cl";
int main() {
    printf("%d\n", besideValue());
    return 0;
}
EOF
    out=$(cd "$work" && env -u CLIKE_LIB_DIR "$prefix/bin/clike" --no-cache main.cl 2>&1) || rc=$?
    rm -rf "$prefix" "$work"
    if [ "$rc" -ne 0 ] || [ "$out" != "42" ]; then
        printf 'exit %s, output: %s\n' "$rc" "$out"
        return 1
    fi
}

if [ ! "$CLIKE_BIN" -ef "$BUILD_DIR/clike" ]; then
    harness_report SKIP "clike_module_beside_binary" "A module in lib/clike above the binary is found" "needs this repo's own build"
elif details=$(clike_module_beside_binary_test); then
    harness_report PASS "clike_module_beside_binary" "A module in lib/clike above the binary is found"
else
    harness_report FAIL "clike_module_beside_binary" "A module in lib/clike above the binary is found" "$details"
fi

if [ "$(LC_ALL=C head -c 2 "$CLIKE_BIN" | tr -d '\0')" = '#!' ]; then
    harness_report SKIP "clike_cache_binary_staleness" "Binary timestamp invalidates cached bytecode" "a script stands in for the front end, and its time says nothing"
elif details=$(clike_cache_binary_staleness_test); then
    harness_report PASS "clike_cache_binary_staleness" "Binary timestamp invalidates cached bytecode"
else
    harness_report FAIL "clike_cache_binary_staleness" "Binary timestamp invalidates cached bytecode" "$details"
fi

harness_summary "CLike"
if harness_exit_code; then
    exit 0
fi
exit 1
