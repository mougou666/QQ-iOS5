#!/bin/bash
set -e
TC=${TC:-$HOME/build-ios6/theos-tc/linux/iphone/bin}
ROOT=$(cd "$(dirname "$0")" && pwd)
SDK=${SDK:-$ROOT/sdk/iPhoneOS6.1.sdk}
if [ ! -d "$SDK" ] && [ -f "$ROOT/sdk/iPhoneOS6.1.sdk.zip" ]; then
  mkdir -p "$ROOT/sdk"
  unzip -q "$ROOT/sdk/iPhoneOS6.1.sdk.zip" -d "$ROOT/sdk"
fi
SRC=$ROOT/../bbkh1/BBKH1-QQ-main
IOS=$ROOT/../H1QQ-Source/iOS
OUT=$ROOT/build
rm -rf "$OUT"; mkdir -p "$OUT/obj"

CFLAGS="-target ${TARGET:-armv7-apple-ios6.0} -isysroot $SDK -O2 -std=gnu11 -w -fno-strict-aliasing -DuECC_PLATFORM=0 -include $SRC/h1-qq-native/app/paths.h"
INC="-I$SRC/port/include -I$SRC/port/src -I$SRC/port/include -I$IOS/jni -I$SRC/h1-qq-native/third_party/monocypher -I$SRC/h1-qq-native/third_party/micro-ecc -I$SRC/h1-qq-native -I$SRC/h1-qq-native/app -I$SRC/h1-qq-native/net -I$SRC/h1-qq-native/platform -I$SRC/h1-qq-native/core -I$SRC/sdk/sdk/include -I$SRC/third_party/cjson -I$SRC/sdk/sdk/media/third_party/zlib-1.3.1"

CSRC="h1-qq-native/app/native_backend.c h1-qq-native/app/avatars.c h1-qq-native/app/local_history.c h1-qq-native/app/paths.c h1-qq-native/app/saved_session.c h1-qq-native/net/qq_business.c h1-qq-native/net/qq_codec.c h1-qq-native/net/qq_crypto.c h1-qq-native/net/qq_energy.c h1-qq-native/net/qq_qr.c h1-qq-native/net/qq_session.c h1-qq-native/platform/h1_inputs.c h1-qq-native/platform/h1_sign_clock.c h1-qq-native/platform/identity.c h1-qq-native/platform/material_cache.c h1-qq-native/platform/refresh_policy.c h1-qq-native/platform/signer.c h1-qq-native/core/core.c sdk/sdk/media/draw.c third_party/cjson/cJSON.c h1-qq-native/third_party/monocypher/monocypher.c h1-qq-native/third_party/micro-ecc/uECC.c sdk/sdk/media/third_party/zlib-1.3.1/adler32.c sdk/sdk/media/third_party/zlib-1.3.1/crc32.c sdk/sdk/media/third_party/zlib-1.3.1/inflate.c sdk/sdk/media/third_party/zlib-1.3.1/inftrees.c sdk/sdk/media/third_party/zlib-1.3.1/inffast.c sdk/sdk/media/third_party/zlib-1.3.1/trees.c sdk/sdk/media/third_party/zlib-1.3.1/zutil.c sdk/sdk/media/third_party/zlib-1.3.1/uncompr.c"

OBJS=""
for f in $CSRC; do
  o=$OUT/obj/$(basename "$f" .c).o
  "$TC/clang" $CFLAGS $INC -c "$SRC/$f" -o "$o"
  OBJS="$OBJS $o"
done
for f in "$IOS/jni/host_ios.c" "$IOS/jni/host_net_ios.c" "$IOS/jni/host_image_ios.c" "$ROOT/src/glue.c"; do
  o=$OUT/obj/$(basename "$f" .c).o
  "$TC/clang" $CFLAGS $INC -c "$f" -o "$o"
  OBJS="$OBJS $o"
done
for f in "$IOS/src/Http.m" "$ROOT/src/main.m"; do
  o=$OUT/obj/$(basename "$f" .m).o
  "$TC/clang" $CFLAGS $INC -fobjc-runtime=ios-5.0 -fno-objc-arc -c "$f" -o "$o"
  OBJS="$OBJS $o"
done

"$TC/clang" -target ${TARGET:-armv7-apple-ios6.0} -isysroot $SDK -fuse-ld=$TC/ld \
  -Wl,-adhoc_codesign -Wl,-undefined,dynamic_lookup -Wl,-L,$SDK/usr/lib -Os -o "$OUT/QQ" $OBJS \
  -F$SDK/System/Library/Frameworks -framework UIKit -framework Foundation -framework CoreGraphics -framework QuartzCore -framework CFNetwork -lobjc -lSystem

APP=$OUT/Payload/QQ.app
mkdir -p "$APP"
cp "$OUT/QQ" "$APP/QQ"
cp "$ROOT/Info.plist" "$APP/Info.plist"
cp "$ROOT/src/index.html" "$APP/index.html"
rm -f "$APP"/Icon.png "$APP"/Icon@2x.png "$APP"/Icon-72.png "$APP"/Icon-72@2x.png "$APP"/iTunesArtwork.png
cp "$ROOT/icons/Icon.png" "$APP/Icon.png"
"$TC/ldid" -S "$APP/QQ" || true
chmod +x "$APP/QQ"
file "$APP/QQ"
echo BUILD_OK
