#!/bin/bash
# ============================================================
#  OneSFTP – byg OneSFTP.exe i MSYS2 CLANG64
#  (c) 2026 Knud Kjølhede Petersen
#
#  Kør fra "MSYS2 CLANG64"-terminalen i kilde-mappen:
#     ./byg.sh
#
#  Fra 1.7.0 bygges med clang + lld, fordi kun de kan lave
#  Control Flow Guard (CFG) og CET-skyggestak-mærket i en mingw-exe.
#
#  libssh2 (SSH/SFTP) og OpenSSL 3.5 LTS (kryptografien til SSH,
#  inkl. kvantesikker ML-KEM og Argon2id) ligger med i mapperne
#  libssh2/ og openssl/ og bygges direkte ind i OneSFTP.exe –
#  ingen DLL'er, intet hentes fra nettet.
#
#  Før hvert byg kontrolleres ALLE filer mod libssh2.sha256 og
#  openssl.sha256. Er en eneste fil ændret, bygges der IKKE.
#
#  OpenSSL bygges uden alt, OneSFTP ikke bruger: ingen indlæsning af
#  openssl.cnf, ingen moduler/engines (DLL'er), ingen TLS, ingen
#  netværk – kun kryptografien. Så kan en fremmed openssl.cnf eller
#  DLL på pc'en ikke påvirke OneSFTP.
# ============================================================
set -e
cd "$(dirname "$0")"

OSSL="$PWD/openssl-clang64"        # bygget OpenSSL (laves første gang)
LIB="$PWD/libssh2-clang64"         # bygget libssh2 (laves første gang)

if [ "$MSYSTEM" != "CLANG64" ]; then
    echo "FEJL: Kør byg.sh fra 'MSYS2 CLANG64'-terminalen (ikke $MSYSTEM)."
    exit 1
fi

kontrol() {    # kontrol <mappe> <liste>
    if [ ! -f "$2" ] || [ ! -d "$1" ]; then
        echo "FEJL: mappen $1/ eller $2 mangler."
        exit 1
    fi
    if ! (cd "$1" && sha256sum -c --quiet "../$2"); then
        echo
        echo "FEJL: $1-kildekoden passer ikke med kontrollisten $2."
        echo "      En eller flere filer er ændret eller mangler – bygger IKKE."
        exit 1
    fi
    echo "   OK – $(wc -l < "$2") filer i $1/ kontrolleret ($(cut -c1-12 "$1/COMMIT"))"
}

echo "== Kontrollerer kildekoden =="
kontrol libssh2 libssh2.sha256
kontrol openssl openssl.sha256
STAMP="$(cat libssh2.sha256 openssl.sha256 | sha256sum | cut -d' ' -f1)"

# tidligere byggede biblioteker fra en anden kildekode smides ud
for d in "$OSSL" "$LIB"; do
    if [ -d "$d" ] && [ "$(cat "$d/STAMP" 2>/dev/null)" != "$STAMP" ]; then
        echo "== $d er fra en anden kildekode – bygger forfra =="
        rm -rf "$d"
    fi
done

if [ ! -f "$OSSL/lib/libcrypto.a" ] || [ ! -f "$LIB/lib/libssh2.a" ]; then
    echo "== Første gang: installerer værktøjer (MSYS2's egne, signerede pakker) =="
    pacman -S --needed --noconfirm mingw-w64-clang-x86_64-clang mingw-w64-clang-x86_64-lld \
        mingw-w64-clang-x86_64-cmake mingw-w64-clang-x86_64-ninja make perl
fi

HARD="-O2 -mguard=cf -fstack-protector-strong -D_WIN32_WINNT=0x0A00"

if [ ! -f "$OSSL/lib/libcrypto.a" ]; then
    echo "== Bygger OpenSSL 3.5 (kun kryptografi, med CFG) – tager 5-15 minutter =="
    rm -rf openssl-byg && mkdir openssl-byg
    (cd openssl-byg && CC=clang AR=llvm-ar RANLIB=llvm-ranlib RC="$(command -v windres || command -v llvm-windres)" \
        perl ../openssl/Configure mingw64 --prefix="$OSSL" --libdir=lib \
        --openssldir=/onesftp-ingen-openssl-konfiguration \
        no-shared no-module no-dso no-engine no-autoload-config no-legacy no-tests no-docs no-apps \
        no-ui-console no-ssl no-dtls no-tls no-quic no-srp no-comp no-ct no-ocsp no-cmp no-cms no-ts \
        no-http no-sock no-srtp no-filenames no-winstore no-ec2m no-sm2 no-sm3 no-sm4 no-gost \
        enable-ec_nistp_64_gcc_128 $HARD && make -j4 build_libs && make install_dev)
    echo "$STAMP" > "$OSSL/STAMP"
    rm -rf openssl-byg
fi

if [ ! -f "$LIB/lib/libssh2.a" ]; then
    echo "== Bygger libssh2 (OpenSSL-udgaven, med ML-KEM og CFG) =="
    rm -rf libssh2-byg
    cmake -S libssh2 -B libssh2-byg -G Ninja -DCMAKE_C_COMPILER=clang \
        -DCRYPTO_BACKEND=OpenSSL -DOPENSSL_ROOT_DIR="$OSSL" -DOPENSSL_USE_STATIC_LIBS=ON \
        -DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF \
        -DENABLE_ZLIB_COMPRESSION=OFF -DLIBSSH2_BUILD_DOCS=OFF -DLIBSSH2_DISABLE_INSTALL=ON \
        -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS="$HARD"
    cmake --build libssh2-byg
    mkdir -p "$LIB/lib"
    cp libssh2-byg/src/libssh2.a "$LIB/lib/"
    cp -r libssh2/include "$LIB/"
    echo "$STAMP" > "$LIB/STAMP"
    rm -rf libssh2-byg
fi

echo "== Bygger OneSFTP.exe =="
RC="$(command -v windres || command -v llvm-windres)"
# --codepage=65001: onesftp.rc er UTF-8. llvm-windres (MSYS2 CLANG64) ignorerer
# "#pragma code_page" og ville ellers lave æ/ø/å om til Ã¦/Ã¸/Ã¥ i menuer og vinduer.
"$RC" --codepage=65001 onesftp.rc -O coff -o onesftp_res.o
if perl -0777 -ne 'exit(/\xc3\x00[\x85\x86\x98\xa5\xa6\xb8]\x00/ ? 0 : 1)' onesftp_res.o; then
    echo "FEJL: æ/ø/å er blevet forkert kodet i ressourcerne (onesftp.rc) – bygger IKKE."
    exit 1
fi
# loadcfg.S: CFG-tabellerne + "hent faste DLL'er KUN fra System32" (DependentLoadFlags)
clang -c loadcfg.S -o loadcfg.o

# DLL'er uden for Windows' "KnownDLLs" indlæses forsinket (delay-load), så de
# først hentes efter at programmet har låst DLL-søgningen til System32.
# Det beskytter mod DLL-plantning (fx en falsk winhttp.dll i Overførsler).
mkdir -p delaylib
DL="-L delaylib"
for d in winhttp crypt32 mpr netapi32 secur32 uxtheme bcrypt dwmapi wtsapi32; do
    llvm-dlltool -m i386:x86-64 -d "delay/$d.def" -l "delaylib/lib${d}_dl.a"
    DL="$DL -l${d}_dl -Wl,--delayload=$d.dll"
done

# -Wall -Wextra: compilerens advarsler er slået til (og holdes på nul)
clang -O2 -fstack-protector-strong -D_FORTIFY_SOURCE=2 -mguard=cf -municode -mwindows -static \
    -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wno-unknown-pragmas \
    -I"$LIB/include" -I"$OSSL/include" \
    util.c local.c sites.c ini.c tls.c vault.c theme.c proto_ftp.c proto_ssh.c proto_dav.c proto_s3.c proto_azure.c proto_smb.c proto_tftp.c keyconv.c ppk.c enterprise.c glossary.c update.c export.c dnd.c logwin.c about.c tech.c importapp.c jobs.c dialogs.c colors.c lang.c ui.c onesftp_res.o loadcfg.o \
    -o OneSFTP.exe -L"$LIB/lib" -lssh2 -L"$OSSL/lib" -lcrypto $DL \
    -lws2_32 -lcomctl32 -lshlwapi -lole32 -luuid -lshell32 -lcomdlg32 -luser32 -lgdi32 -ladvapi32 -lssp \
    -fuse-ld=lld -Wl,--dynamicbase,--nxcompat,--high-entropy-va -Wl,--Xlink=-cetcompat
llvm-strip OneSFTP.exe
rm -rf onesftp_res.o loadcfg.o delaylib

echo "== Kontrollerer beskyttelsen i OneSFTP.exe (cfgtjek) =="
# cfgtjek kontrollerer CFG, CET, ASLR/DEP og at Windows' TLS-callbacks står i CFG-tabellen.
# (Mangler de, går programmet ned med 0xC0000409 ved start – det skete i den første 1.7.0.)
clang -O2 cfgtjek.c -o cfgtjek.exe
if ! ./cfgtjek.exe OneSFTP.exe; then
    echo
    echo "FEJL: OneSFTP.exe består ikke kontrollen og må ikke bruges."
    echo "      Opdatér MSYS2 (pacman -Syu) og byg igen."
    rm -f cfgtjek.exe
    exit 1
fi
rm -f cfgtjek.exe
ls -la OneSFTP.exe
echo "== Færdig =="
