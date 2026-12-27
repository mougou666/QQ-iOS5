# QQ iOS 5 真号版（v1.2.8）

在 iPhone 4s / iOS 5+ 的 WebView 里运行的老版本风格 QQ 客户端。原生壳负责网络、协议、登录态和文件，界面是单文件 HTML/CSS/JS（ES5，兼容旧 WebKit）。协议引擎纯 C 实现，无 Python 后端、无数据库。

> 仅供学习与个人研究使用，非腾讯官方客户端。请勿用于任何商业用途。

## 功能

- 扫码登录、登录态加密保存（`H1QQ.SES`）、重启恢复
- 最近会话、好友私聊、群聊、收发图片、表情、云端收藏表情
- 好友列表（按 QQ 好友分组折叠、搜索、好友资料）
- 群列表（我创建的群 / 我管理的群 / 其他QQ群 分组折叠、群资料）
- 按 QQ 号搜索用户、发送好友申请
- 空间、音乐入口
- 配色：原版青色 + 8 种主题色（设置内切换，持久化）、深色模式、头像形状
- 扫码页“清除”可重置本地全部数据

## 目录结构

```
qqios/                          iOS 宿主工程
  src/index.html                UI（单文件 HTML/CSS/JS，ES5）
  src/main.m                    WebView 宿主、JS 桥、前后台生命周期
  src/glue.c                    引擎与 UI 的桥接
  Info.plist                    Bundle 配置（MinimumOSVersion 5.0）
  build.sh                      编译脚本（自动解压 iOS 6.1 SDK）
  icons/Icon.png                应用图标
  sdk/iPhoneOS6.1.sdk.zip       编译用 iOS 6.1 SDK
H1QQ-Source/iOS/                iOS 宿主层（host_ios / host_net_ios / host_image_ios / Http.m）
bbkh1/BBKH1-QQ-main/
  h1-qq-native/                 C 协议引擎（app / net / platform / core / third_party）
  port/                         移植层头文件
  sdk/sdk/media/draw.c          绘图实现
  third_party/cjson/            cJSON
LICENSE                         GPL-3.0
```

## 编译

环境要求：Linux + 已配置好的 iOS 旧版工具链（默认 `~/build-ios6/theos-tc/linux/iphone/bin`），可用 `TC=/path/to/bin` 覆盖。

```bash
cd qqios
./build.sh
```

首次编译会自动解压 `qqios/sdk/iPhoneOS6.1.sdk.zip` 到 `qqios/sdk/iPhoneOS6.1.sdk/`，产物在 `qqios/build/Payload/QQ.app`。

签名需要自己的证书，仓库不包含证书和描述文件：

```bash
rcodesign sign --p12-file your.p12 --p12-password '***' \
  --entitlements-xml-file ent.plist qqios/build/Payload/QQ.app
cd qqios/build && zip -qry QQ.ipa Payload
```

## 说明

- 登录态：登录成功后加密写入 `Documents/.../QQ/H1QQ.SES`。退后台不保活，由系统挂起；回前台用票据恢复登录。只有手动退出/清除数据才会删除票据。
- 好友/群分组来自 `friendlist.getFriendGroupList` 与 `friendlist.GetTroopListReqV2` 的响应；折叠状态保存在 WebView 本地存储。
- 文件数：不超过 100 个（不含构建产物和 SDK 解压目录）。

## 许可证

GPL-3.0，见 `LICENSE`。
