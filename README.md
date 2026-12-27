# QQ iOS 5 真号版（v1.3.1 · Build 1227）

在 iPhone 4S / iOS 5+ 的 WebView 里运行的老版本风格 QQ 客户端。原生壳负责网络、协议、登录态和文件，界面是单文件 HTML/CSS/JS（ES5，兼容旧 WebKit）。协议引擎纯 C 实现，无 Python 后端、无数据库。

> 仅供学习与个人研究使用，非腾讯官方客户端。请勿用于任何商业用途。

## 相对 v1.2.8 的更新

- **个人资料页**：头像、昵称、QQ 号、性别、年龄、星座；QQ 等级、等级图标、活跃天数、距下一级天数；个人名片。
- **QQ 空间信息**：我的空间 / 空间名称、说说数、访客数（含今日）、相册照片数，可打开完整空间。
- **消息细节**：区分显示 `[图片]`、`[表情]`、`[动画表情]`、`[语音]`、`[非文字消息]`。
- **头像点击**：群聊和私聊里点击对方头像直接打开对方资料页（不再当成图片放大，也不再需要返回才出现）。
- **侧滑栏**：新增「设备」（型号 / 名称、系统版本、屏幕规格、处理器架构、缓存占用、可用存储、当前电量）、「打赏」、可滚动列表；调整 QQ 空间 / 音乐入口位置。
- **适配**：支持 iPad 与 iPhone 5 四英寸屏；iPad 支持横竖屏，iPhone 保持竖屏；补充应用图标。
- **版本信息**：关于页显示 `版本 1.3.1 · Build 1227`。
- **登录态**：加密会话升级为 `H1QQSES2`，额外保存 `skey` 与 `vip.qq.com` / `qzone.qq.com` 的 `p_skey`、`pt4_token`，用于 QQ 等级等登录态接口；旧版（1.2.8）会话文件不再兼容，升级后需重新扫码登录一次。
- **杂项**：去除 QQ 空间与打赏页共用返回历史导致的串页；增加测试文件包中未包含的图标与构建脚本改动。

### 本版移除的功能

- 个人资料页的「生日 / 地区 / 个性签名」显示（空间未登录时无法取到真实值，已按需求移除）。
- 「QQ 会员 / 超级会员」「勋章 · 荣誉墙」「空间等级 / 积分」「精选照片」入口。
- 「编辑个性签名 / 编辑资料」功能。

## 功能

- 扫码登录、登录态加密保存（`H1QQ.SES`）、重启恢复
- 最近会话、好友私聊、群聊、收发图片、表情、云端收藏表情
- 好友列表（按 QQ 好友分组折叠、搜索、好友资料）
- 群列表（我创建的群 / 我管理的群 / 其他 QQ 群 分组折叠、群资料）
- 按 QQ 号搜索用户、发送好友申请
- 个人主页 / 资料、设备信息、QQ 空间、音乐、打赏入口
- 配色：原版青色 + 8 种主题色（设置内切换，持久化）、深色模式、头像形状
- 扫码页「清除」可重置本地全部数据

## 目录结构

```
qqios/                          iOS 宿主工程
  src/index.html                UI（单文件 HTML/CSS/JS，ES5）
  src/main.m                    WebView 宿主、JS 桥、前后台生命周期
  src/glue.c                    引擎与 UI 的桥接
  Info.plist                    Bundle 配置（MinimumOSVersion 5.0）
  build.sh                      编译脚本（自动解压 iOS 6.1 SDK）
  icons/Icon*.png               应用图标（新增 iPhone@2x / iPad / Small 尺寸）
  sdk/iPhoneOS6.1.sdk.zip       编译用 iOS 6.1 SDK
H1QQ-Source/iOS/                iOS 宿主层（host_ios / host_net_ios / host_image_ios / Http.m）
bbkh1/BBKH1-QQ-main/
  h1-qq-native/                 C 协议引擎（app / net / platform / core / third_party）
  port/                         移植层头文件
  sdk/sdk/media/draw.c          绘图实现
  third_party/cjson/            cJSON
LICENSE                         GPL-3.0
```

## 本次修改文件（相对 v1.2.8）

```
README.md
qqios/Info.plist
qqios/build.sh
qqios/src/index.html
qqios/src/main.m
qqios/icons/Icon@2x.png
qqios/icons/Icon-72.png
qqios/icons/Icon-72@2x.png
qqios/icons/Icon-Small.png
qqios/icons/Icon-Small@2x.png
bbkh1/BBKH1-QQ-main/h1-qq-native/app/native_backend.c
bbkh1/BBKH1-QQ-main/h1-qq-native/app/qq.h
bbkh1/BBKH1-QQ-main/h1-qq-native/app/saved_session.c
bbkh1/BBKH1-QQ-main/h1-qq-native/net/qq_business.c
bbkh1/BBKH1-QQ-main/h1-qq-native/net/qq_session.c
bbkh1/BBKH1-QQ-main/h1-qq-native/net/qq_session.h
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

- 登录态：登录成功后加密写入 `Documents/.../QQ/H1QQ.SES`（`H1QQSES2` 格式）。退后台不保活，由系统挂起；回前台用票据恢复登录。只有手动退出/清除数据才会删除票据。
- 数据获取：空间公开信息来自 `xiaoapi.cn/v1/qzone_info.php`；QQ 等级来自 `club.vip.qq.com` 登录态接口（使用 `p_skey` + `skey`）；空间登录页当前无法解析出生日/地区/签名，因此界面已移除对应字段。
- 好友/群分组来自 `friendlist.getFriendGroupList` 与 `friendlist.GetTroopListReqV2` 的响应；折叠状态保存在 WebView 本地存储。
- 文件数：不超过 100 个（不含构建产物和 SDK 解压目录）。

## 许可证

GPL-3.0，见 `LICENSE`。