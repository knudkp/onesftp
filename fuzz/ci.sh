#!/bin/bash
# ============================================================
#  OneSFTP – byg og kør ALLE fuzz-test (bruges af GitHub Actions: fuzz.yml)
#
#  Kører alt det, der læser data fra servere og filer, med tilfældigt
#  ødelagte data under AddressSanitizer + UndefinedBehaviorSanitizer.
#  Finder testen et nedbrud, stopper den med fejl, og det ødelæggende
#  input gemmes i fuzz/ud/ (crash-*, leak-*, timeout-*).
#
#  Kræver Linux med clang, python3 og libssl-dev.
#     ./ci.sh            60 sekunder pr. mål (18 mål ≈ 18 minutter)
#     ./ci.sh 600        10 minutter pr. mål
# ============================================================
set -euo pipefail
cd "$(dirname "$0")"
T=${1:-60}
CC=${CC:-clang}
F="-g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -w"

echo "== Trækker funktionerne ud af OneSFTP's kilde =="
python3 gen.py
python3 gen13.py
python3 gen14.py
python3 gen15.py
python3 gen17.py
python3 gen18.py
python3 gen19.py

echo "== Bygger fuzz-målene =="
mkdir -p ud
for t in 1 2 3 4 5 6 7 8 9; do $CC $F -DT=$t fuzz.c -o ud/fz$t; done
$CC $F kc/drv.c ../ppk.c -lcrypto -o ud/fz10
$CC $F fzupd.c -o ud/fz12
$CC $F fz13.c -o ud/fz13
$CC $F fz14.c -o ud/fz14
$CC $F fz15.c -o ud/fz15
$CC $F fz16.c ../ppk.c -lcrypto -o ud/fz16
$CC $F fz17.c -o ud/fz17
$CC $F fz18.c -o ud/fz18
$CC $F fz19.c -o ud/fz19

dict() {      # ordbog til mål, hvor den hjælper
    case $1 in
        4|5|6|7) echo "-dict=xml.dict" ;;
        13) echo "-dict=ini.dict" ;;
        14) echo "-dict=imp.dict" ;;
        15) echo "-dict=lang.dict" ;;
    esac
}

FEJL=0
for t in 1 2 3 4 5 6 7 8 9 10 12 13 14 15 16 17 18 19; do
    echo "== Mål $t ($T sekunder) =="
    mkdir -p "ud/korpus$t"
    START=""
    [ -d "startinput/$t" ] && START="startinput/$t"
    # shellcheck disable=SC2046
    if ! ./ud/fz$t "ud/korpus$t" $START $(dict $t) -max_total_time="$T" -rss_limit_mb=2048 \
         -timeout=10 -artifact_prefix="ud/fz$t-" -print_final_stats=1 2>"ud/fz$t.log"; then
        echo "!! Mål $t fandt en fejl:"
        grep -E "ERROR|SUMMARY|runtime error" "ud/fz$t.log" | head -20 || true
        FEJL=1
    else
        grep -E "stat::number_of_executed_units" "ud/fz$t.log" || true
    fi
done

if [ $FEJL -ne 0 ]; then
    echo "FEJL: mindst ét fuzz-mål fandt en fejl – se ud/*.log og ud/fz*-crash-*"
    exit 1
fi
echo "== Alle fuzz-mål kørte uden fejl =="
