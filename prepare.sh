#!/bin/bash
set -euo pipefail

checkout() {
  git init -q "$1"
  git -C "$1" fetch -q --depth=1 "https://github.com/$2.git" "$3"
  git -C "$1" checkout -q --detach FETCH_HEAD
  test "$(git -C "$1" rev-parse HEAD)" = "$3"
}
raw() {
  mkdir -p "$(dirname "$2")"
  curl -fsSL --retry 2 "https://raw.githubusercontent.com/$1" -o "$2"
}
checkout UniXNU UniXNU/UniXNU f6d2ecbb5efb16acddbdfba6dba3b93abda0a144
# Meson's explicit cross compiler bypasses its automatic ccache detection.
git -C UniXNU apply - <<'PATCH'
diff --git a/scripts/build-turnip-darwin.py b/scripts/build-turnip-darwin.py
--- a/scripts/build-turnip-darwin.py
+++ b/scripts/build-turnip-darwin.py
@@ -72,3 +72,3 @@
         '[binaries]\nc = %r\ncpp = %r\nobjc = %r\nar = %r\nstrip = %r\npkg-config = \'/usr/bin/false\'\n'
-        % (find('clang'), find('clang++'), find('clang'), find('ar'), find('strip')) +
+        % (['ccache', find('clang')], ['ccache', find('clang++')], ['ccache', find('clang')], find('ar'), find('strip')) +
         "[host_machine]\nsystem = 'darwin'\ncpu_family = 'aarch64'\ncpu = 'arm64'\nendian = 'little'\n"
PATCH
# E16IR uses the iOS flat-bundle marker path. The main tree's older driver
# searches two directories above the marker and returns no Metal device.
if [[ ${1:-full} == metal ]]; then
  git -C UniXNU submodule update --init --depth=1 --jobs=3 drivers/Adreno740 drivers/GopFramebuffer drivers/NativeMetal drivers/AdrenoMetal
else
  git -C UniXNU submodule update --init --recursive --depth=1 --jobs=6
fi
metal=UniXNU/drivers/NativeMetal
rev=7b8620cbd28a257d87d67d1ce3298dd4ad7f8911
git -C "$metal" fetch -q --depth=1 origin "$rev"
git -C "$metal" checkout -q --detach "$rev"
if [[ ${1:-full} == metal ]]; then exit 0; fi

checkout socrates huoxk/UniXNU-socrates f8491261c70e4d1364de6b80f522142908b210a5
git -C socrates apply --whitespace=nowarn ../socrates.patch
git -C UniXNU/drivers/Adreno740 apply ../../../adreno740.patch
profile=ios-27.0.1-24A446
for file in profile.toml abi/original-classes.json configs/ios.config patches/xnu/series; do
  path="profiles/os/$profile/$file"
  raw "Emilelu/UniXNU-mondrian/dbef68d61974ff5e39310f653d148679b9d67fda/$path" "UniXNU/$path"
done
for volume in OS SystemOS; do
  for file in manifest.header.bin trusted-key.bin verification.json; do
    path="scripts/policies/$profile/$volume/$file"
    raw "MoyuZJ912/UniXNU-aston/b8832d72e731349c948e82f68c8fbdfc9501ae1d/$path" "socrates/$path"
  done
done
# Shared ShengInputTransport compile check; Socrates links Goodix instead of Novatek.
file=novatek/novatek_nt36532_n81a_fw_csot.bin
raw "ianchb/sheng-firmware/2c1e2729a085c7f0470c855d236e49455c4601f0/$file" "socrates/.cache/firmware/$file"
echo "750508bb4d75472d35ce5852ec8470d66afa6bf4a4274c136b3759034260ef59  socrates/.cache/firmware/$file" | shasum -a 256 -c -
git -C socrates submodule update --init --recursive --depth=1 --jobs=6
# The bundled 24A446 identities describe iPad17,3, not the iPhone17,2 kernelcache.
# XnuPrelink selects reviewed mappings by kernelcache digest and entry.
pins=UniXNU/kits/XnuPrelink/fixtures/fileset-24A446-d94ap-symbols.json
raw "MoyuZJ912/UniXNU-aston/b8832d72e731349c948e82f68c8fbdfc9501ae1d/scripts/${pins##*/}" "$pins"
echo "377e220a2ab1d7d03265b6049a48dcf0273d6154cf70672e0ea9f7eaa87a07b0  $pins" | shasum -a 256 -c -
cp fileset-24A446-d94ap-apfs-symbols.json "${pins%/*}/"
# The userspace supplicant runs before the kernel's usual source-fetch step.
# Use the stable maintainer's mirror; the upstream lock still enforces both Git IDs.
GIT_CONFIG_COUNT=1 \
GIT_CONFIG_KEY_0=url.https://github.com/gregkh/linux.git.insteadOf \
GIT_CONFIG_VALUE_0=https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git \
  bash socrates/drivers/Ath12kWifi/tools/fetch-sources.sh
bash socrates/drivers/Ath12kWifi/tools/fetch-sources.sh --check
iris=socrates/drivers/QcomIris
rev=$(jq -r .linux.commit "$iris/tools/source-lock.json")
while read -r file; do
  raw "gregkh/linux/$rev/$file" "$iris/deps/linux/$file"
done < <(jq -r '.linux.files | keys[]' "$iris/tools/source-lock.json")
python3 "$iris/tools/fetch-sources.py" --offline
python3 UniXNU/unixnu defconfig socrates_ios27_defconfig -D socrates
