QQ iOS 5 真号版 源码包

目录：
- qqios/src/index.html        UI（单文件 HTML/CSS/JS，ES5，iOS5 兼容）
- qqios/src/main.m            iOS 宿主、WebView 桥、原生 purge/clear/logout 命令
- qqios/src/glue.c            引擎与 UI 的桥接
- qqios/Info.plist            包配置（com.mougou.mqq，MinimumOSVersion 5.0）
- qqios/build.sh              编译脚本（默认 iOS 6.1 SDK、armv7-apple-ios6.0）
- qqios/sdk/iPhoneOS6.1.sdk.zip 编译用 iOS 6.1 SDK（一个压缩包，build.sh 会自动解压）
- qqios/icons/Icon.png        唯一应用图标（512×512）
- H1QQ-Source/iOS/            iOS 宿主层（jni/host_*.c、src/Http.m）
- bbkh1/BBKH1-QQ-main/h1-qq-native/   真号 C 协议引擎源码
- bbkh1/BBKH1-QQ-main/port/           移植层头文件
- bbkh1/BBKH1-QQ-main/third_party/    cJSON / monocypher / micro-ecc
- bbkh1/BBKH1-QQ-main/sdk/sdk/include 编译所需 SDK 头
- bbkh1/BBKH1-QQ-main/sdk/sdk/media/third_party/zlib-1.3.1  zlib 源码

编译：
  cd qqios && ./build.sh
需要本机已有 ~/build-ios6/theos-tc/linux/iphone 工具链；iOS 6.1 SDK 已放在 qqios/sdk/iPhoneOS6.1.sdk.zip，build.sh 首次编译会自动解压。
签名证书/私钥没有放进压缩包；用你自己的 p12 和 rcodesign 签名，
包内不要放 embedded.mobileprovision。

扫码页“清除”按钮：
  JS 发 qqx://purge，原生取消当前登录线程，关闭引擎，
  删除整个 Documents 后重建，并重新生成 H1QQ.ID，再重载扫码页。

最近列表：最多 100 条，前端与原生 qq_local_recent 都已改为 100。

文件数：98 个（不含解压后的 SDK），可直接上传 GitHub。
