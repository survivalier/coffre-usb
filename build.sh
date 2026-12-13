#!/bin/sh
# À lancer sur la plus ancienne distribution que vous voulez prendre en charge (x86_64)
set -e
cd "$(dirname "$0")"
PATH="$PATH:/usr/sbin:/sbin"
for m in fuse3 libsodium; do
    pkg-config --exists $m || { echo "Bibliothèque manquante : $m"; echo "Installez : sudo apt install pkg-config libsodium-dev libfuse3-dev"; exit 1; }
done
rm -rf build && mkdir -p bin build/root/bin build/root/lib build/outils app/dist
gcc -O2 -Wall -Wno-unused-function -o bin/coffre-creer src/creer.c -lsodium
gcc -O2 -Wall -Wno-unused-function -static $(pkg-config --cflags fuse3) -o build/root/demon src/demon.c -lfuse3 -lsodium -lpthread -ldl

deps() { ldd "$1" | grep -o '/[^ )]*' || true; }

# Outils utilisés par le daemon, avec leurs bibliothèques et le chargeur
for t in umount lsblk mountpoint fuser; do
    p=$(command -v "$t") || { echo "Outil manquant : $t"; exit 1; }
    cp -L "$p" build/root/bin/
    for l in $(deps "$p"); do cp -L "$l" build/root/lib/; done
done
cp -L "$(gcc -print-file-name=libgcc_s.so.1)" build/root/lib/
tar -czf app/root.tar.gz -C build/root .

(cd app && npm install --save-dev electron electron-builder && npx electron-builder --linux dir)

# Bibliothèques d'Electron (la glibc et les pilotes graphiques restent ceux du PC)
AD=app/dist/linux-unpacked
mkdir -p $AD/usr/lib
NSS=$(dirname "$(gcc -print-file-name=libc.so.6)")
NSS=$(ls -d "$NSS/nss" /usr/lib/x86_64-linux-gnu/nss 2>/dev/null | head -n1)
[ -n "$NSS" ] && cp -L "$NSS"/*.so $AD/usr/lib/
for f in $AD/coffre $AD/usr/lib/*.so; do deps "$f"; done | sort -u |
  grep -Ev '/(ld-linux|lib(c|m|dl|rt|pthread|resolv|stdc\+\+|gcc_s|GL|GLX|GLdispatch|EGL|drm|gbm)\.so)' |
  grep -v "$PWD" | while read -r l; do cp -L "$l" $AD/usr/lib/; done

cat > $AD/AppRun <<'FIN'
#!/bin/sh
D=$(dirname "$(readlink -f "$0")")
export LD_LIBRARY_PATH="$D/usr/lib:$D"
exec "$D/coffre" --no-sandbox --ozone-platform=x11 "$@"
FIN
chmod +x $AD/AppRun
printf '[Desktop Entry]\nType=Application\nName=Coffre\nExec=coffre\nIcon=coffre\nCategories=Utility;\n' > $AD/coffre.desktop
cp app/icones/coffre-256.png $AD/coffre.png
cp app/icones/coffre-256.png $AD/.DirIcon

# appimagetool : AppImage à runtime statique, sans libfuse2
curl -fL -o build/outils/appimagetool https://github.com/AppImage/appimagetool/releases/download/continuous/appimagetool-x86_64.AppImage
chmod +x build/outils/appimagetool
ARCH=x86_64 build/outils/appimagetool --appimage-extract-and-run $AD app/dist/Coffre
echo "OK. Créer une clé : ./creer.sh"
