#!/usr/bin/env bash
# Reports AVX2 / FMA / BMI / AVX-512 instructions in a Windows binary (static scan, per function).
#   check-cpu-features.sh <file> [--strict]
# Statically linked OpenSSL contains hand-written asm for AVX2/AVX-512/BMI2 that it selects at RUN TIME from cpuid, so
# those functions are listed as "dispatched" and are fine on an Intel i5-3470 (AVX1). Everything else is "other".
# Default: exit 1 only if "other" code uses AVX-512. --strict (use for OUR binaries): exit 1 if "other" code uses any of them,
# i.e. a compiler flag or a new dependency that silently needs a newer CPU than the minimum.
# tzcnt/lzcnt are not counted: compilers emit them as "rep bsf/bsr", which older CPUs execute as plain bsf/bsr.
# GL_DISPATCH_ALLOW='^$' disables the OpenSSL excuse list (used for libvpx).
# Tool: $OBJDUMP, else llvm-objdump (Windows runners ship LLVM), else objdump.
set -euo pipefail
f="${1:?file}"; strict="${2:-}"; d="$(mktemp)"; trap 'rm -f "$d"' EXIT
OD="${OBJDUMP:-}"
if [ -z "$OD" ]; then
  for c in llvm-objdump "/c/Program Files/LLVM/bin/llvm-objdump.exe" objdump; do command -v "$c" >/dev/null 2>&1 && { OD="$c"; break; }; [ -x "$c" ] && { OD="$c"; break; }; done
fi
[ -n "$OD" ] || { echo "no objdump available; cannot check $f" >&2; exit 2; }
case "$OD" in *llvm*) "$OD" -d --no-show-raw-insn --x86-asm-syntax=intel "$f" > "$d" 2>/dev/null ;; *) "$OD" -d --no-show-raw-insn -M intel "$f" > "$d" 2>/dev/null ;; esac
[ -s "$d" ] || { echo "could not disassemble $f" >&2; exit 2; }
# per function: class (dispatched = OpenSSL runtime-selected asm, other = everything else), kind, count
# This OpenSSL AVX-512 GCM assembly uses a non-L$ local branch label; it is inside a CPUID-dispatched GCM routine.
DEFAULT_ALLOW='(avx|rsaz|ChaCha20|poly1305|sha[0-9]|aesni|aes_|ecp_nistz|bn_|mulx|x25519|ossl_|__ecp|__bn|__rsaz|keccak|md5|rc4|gcm|ghash|montgomery|OPENSSL|_x86_64|cpuid|whirlpool|camellia|ec_GFp|rsa_)'
# --strict-no-dispatch is for code we build ourselves: no function-name exceptions apply.
if [ "$strict" = "--strict-no-dispatch" ]; then
  strict="--strict"
  dispatch_allow='^# GL_DISPATCH_ALLOW overrides which function names count as run-time-dispatched. For libvpx (built WITHOUT AVX2/AVX-512 on purpose) set it to '^$' so that no
# function is excused: any AVX2/FMA/BMI/AVX-512 instruction in it is then reported (a function merely NAMED *_avx2 must not hide a real one).
awk -v allow="$dispatch_allow" '
  # An archive contains many COFF object members; reset the current function at each member.
  /: file format / { fn=""; next }
  # COFF local assembly labels (for example OpenSSL L$loop40) are not functions.
  # Keep their enclosing function so runtime-dispatched OpenSSL assembly stays classified correctly.
  /^[0-9a-f]+ <.*>:$/ {
    candidate=$2; gsub(/[<>:]/,"",candidate)
    # OpenSSL 3.5.x uses these named local branch labels inside
    # ossl_aes_gcm_setiv_avx512; they are not CPU-dispatch boundaries.
    is_gcm_local = (candidate == "iv_len_12_init_IV" ||
                    candidate == "skip_iv_len_12_init_IV")
    if (candidate !~ /^L\$/ &&
        !(is_gcm_local && fn ~ /gcm_setiv_avx512/))
      fn=candidate
    next
  }
  { cls = (fn ~ allow) ? "dispatched" : "other" }
  /zmm/ { k["avx512"]++; if (cls=="other") { o["avx512"]++; fo[fn]++ } }
  /ymm/ && /[\t ]vp(add|sub|and|or|xor|cmp|min|max|mul|shuf|perm|broadcast|gather|sll|srl|sra|blend|pack|unpck|abs|sign|avg|alignr|movmsk|insert|extract)/ { k["avx2"]++; if (cls=="other") { o["avx2"]++; fo[fn]++ } }
  /[\t ]vfn?m(add|sub)/ { k["fma"]++; if (cls=="other") { o["fma"]++; fo[fn]++ } }
  /[\t ](andn|bextr|shlx|shrx|sarx|rorx|pdep|pext|mulx)[\t ]/ { k["bmi"]++; if (cls=="other") { o["bmi"]++; fo[fn]++ } }
  END { printf "total avx512=%d avx2=%d fma=%d bmi=%d | other avx512=%d avx2=%d fma=%d bmi=%d\n", k["avx512"],k["avx2"],k["fma"],k["bmi"],o["avx512"],o["avx2"],o["fma"],o["bmi"];
        for (f in fo) printf "  other: %s (%d)\n", f, fo[f] }' "$d" > "$d.sum"
echo "$f: $(head -1 "$d.sum")"; tail -n +2 "$d.sum" | sort -t'(' -k2 -rn | head -8
o512=$(head -1 "$d.sum" | sed -E 's/.*other avx512=([0-9]+).*/\1/'); oany=$(tail -n +2 "$d.sum" | wc -l); rm -f "$d.sum"
[ "$o512" = 0 ] || exit 1
if [ "$strict" = "--strict" ] && [ "$oany" != 0 ]; then echo "  -> code outside OpenSSL's runtime-dispatched asm needs more than AVX1: would not run on an Intel i5-3470" >&2; exit 1; fi
exit 0

else
  dispatch_allow="${GL_DISPATCH_ALLOW:-$DEFAULT_ALLOW}"
fi
# GL_DISPATCH_ALLOW overrides which function names count as run-time-dispatched. For libvpx (built WITHOUT AVX2/AVX-512 on purpose) set it to '^$' so that no
# function is excused: any AVX2/FMA/BMI/AVX-512 instruction in it is then reported (a function merely NAMED *_avx2 must not hide a real one).
awk -v allow="${GL_DISPATCH_ALLOW:-$DEFAULT_ALLOW}" '
  # An archive contains many COFF object members; reset the current function at each member.
  /: file format / { fn=""; next }
  # COFF local assembly labels (for example OpenSSL L$loop40) are not functions.
  # Keep their enclosing function so runtime-dispatched OpenSSL assembly stays classified correctly.
  /^[0-9a-f]+ <.*>:$/ {
    candidate=$2; gsub(/[<>:]/,"",candidate)
    # OpenSSL 3.5.x uses these named local branch labels inside
    # ossl_aes_gcm_setiv_avx512; they are not CPU-dispatch boundaries.
    is_gcm_local = (candidate == "iv_len_12_init_IV" ||
                    candidate == "skip_iv_len_12_init_IV")
    if (candidate !~ /^L\$/ &&
        !(is_gcm_local && fn ~ /gcm_setiv_avx512/))
      fn=candidate
    next
  }
  { cls = (fn ~ allow) ? "dispatched" : "other" }
  /zmm/ { k["avx512"]++; if (cls=="other") { o["avx512"]++; fo[fn]++ } }
  /ymm/ && /[\t ]vp(add|sub|and|or|xor|cmp|min|max|mul|shuf|perm|broadcast|gather|sll|srl|sra|blend|pack|unpck|abs|sign|avg|alignr|movmsk|insert|extract)/ { k["avx2"]++; if (cls=="other") { o["avx2"]++; fo[fn]++ } }
  /[\t ]vfn?m(add|sub)/ { k["fma"]++; if (cls=="other") { o["fma"]++; fo[fn]++ } }
  /[\t ](andn|bextr|shlx|shrx|sarx|rorx|pdep|pext|mulx)[\t ]/ { k["bmi"]++; if (cls=="other") { o["bmi"]++; fo[fn]++ } }
  END { printf "total avx512=%d avx2=%d fma=%d bmi=%d | other avx512=%d avx2=%d fma=%d bmi=%d\n", k["avx512"],k["avx2"],k["fma"],k["bmi"],o["avx512"],o["avx2"],o["fma"],o["bmi"];
        for (f in fo) printf "  other: %s (%d)\n", f, fo[f] }' "$d" > "$d.sum"
echo "$f: $(head -1 "$d.sum")"; tail -n +2 "$d.sum" | sort -t'(' -k2 -rn | head -8
o512=$(head -1 "$d.sum" | sed -E 's/.*other avx512=([0-9]+).*/\1/'); oany=$(tail -n +2 "$d.sum" | wc -l); rm -f "$d.sum"
[ "$o512" = 0 ] || exit 1
if [ "$strict" = "--strict" ] && [ "$oany" != 0 ]; then echo "  -> code outside OpenSSL's runtime-dispatched asm needs more than AVX1: would not run on an Intel i5-3470" >&2; exit 1; fi
exit 0
