# VideoChat —— 多人音视频通话(C++ / Qt / WebRTC / Janus)

面向音视频岗位面试展示的完整项目:Qt6 客户端 + 自研 C++ 信令服务器 + Janus SFU + coturn,
支持 **P2P Mesh** 与 **SFU** 两种媒体拓扑,可在登录页一键切换对比。

## 架构

```text
┌──────────────┐   WebSocket+JSON    ┌────────────────────┐
│ Qt6 客户端 A  │◄───────────────────►│ 自研信令服务器       │  Mesh 模式:
│  ┌─────────┐ │    (房间/SDP/ICE)    │ (Boost.Beast, 9000)│  信令转发,媒体两两直连
│  │rtc_engine│ │                    └────────────────────┘
│  │  .dll    │ │   janus-protocol    ┌────────────────────┐
│  │(libwebrtc)│◄───────────────────►│ Janus VideoRoom     │  SFU 模式:
│  └─────────┘ │    (WS 8188)        │ (Docker, SFU)       │  1路上行,N-1路下行
└──────┬───────┘                     └────────────────────┘
       │         RTP/RTCP over DTLS-SRTP (UDP)
       │         ┌────────────────────┐
       └────────►│ coturn (3478)      │  STUN 打洞 / TURN 中继兜底
                 └────────────────────┘
```

组件职责:

- **client/** Qt6 Widgets 界面(登录/宫格/成员列表/摄像头麦克风开关),QWebSocket 信令
- **rtcengine/** libwebrtc 封装 DLL:采集、编解码、PeerConnection、ICE、DTLS-SRTP。
  纯 C ABI —— 因为预编译 libwebrtc 是 /MT(静态 CRT),与 Qt 的 /MD 不能同模块链接
- **server/** 信令服务器:RoomManager / UserSession / SignalingServer,异步 IO + 发送队列
- **deploy/janus/** SFU 容器配置(nat_1_1_mapping + UDP 端口段映射是关键)
- **deploy/coturn/** STUN/TURN 容器配置(长期凭证 demo/demo123)

## 依赖

| 依赖 | 版本/位置 |
| ------ | ---------- |
| Visual Studio 2022 (MSVC x64) | 本机 |
| Qt(MSVC 套件 + WebSockets) | `D:\Qt\6.9.3\msvc2022_64` |
| Boost ≥ 1.89 | `E:\cppsoft\boost_1_89_0` |
| libwebrtc 预编译(shiguredo m150) | `E:\cppsoft\webrtc` |
| Docker Desktop | Janus 与 coturn 容器 |

## 编译

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DBoost_DIR="E:/cppsoft/boost_1_89_0/stage/lib/cmake/Boost-1.89.0" `
  -DCMAKE_PREFIX_PATH="D:/Qt/6.9.3/msvc2022_64"
cmake --build build --config Debug
```

产物:`build\client\Debug\videochat_client.exe`(Qt DLL 已自动部署)、
`build\server\Debug\signaling_server.exe`、`build\rtcengine\Debug\rtc_engine.dll`。

## 运行

```powershell
# 1. SFU 模式需要 Janus(Mesh 模式跳过)
docker compose -f deploy\janus\docker-compose.yml up -d
# 2. STUN/TURN(可选,跨网时需要)
docker compose -f deploy\coturn\docker-compose.yml up -d
# 3. Mesh 模式需要信令服务器(SFU 模式跳过)
build\server\Debug\signaling_server.exe 9000
# 4. 客户端(可多开)
build\client\Debug\videochat_client.exe
```

登录页说明:

- **模式**:P2P Mesh(需信令服务器)/ SFU(需 Janus,房间号必须是数字)
- **ICE**:格式 `uri|user|pass;...`,局域网可留空;默认填了本机 coturn
- 同一台电脑多开时只有第一个实例能占用摄像头(DirectShow 独占),其余实例只收不发

⚠️ **换网络环境后**需同步修改三处宿主机 IP:`deploy/janus/janus.jcfg` 的
`nat_1_1_mapping`、`deploy/coturn/turnserver.conf` 的 `external-ip`、登录页 ICE 地址。

## 跨设备接入(Tailscale)

三个服务都跑在开发机上,别的设备通过 Tailscale 虚拟组网访问(效果等同局域网,
但设备可以在任何网络下)。所有设备用**同一账号**登录 Tailscale。

开发机需要放行防火墙(管理员 PowerShell,一次性):

```powershell
New-NetFirewallRule -DisplayName 'videochat-tcp' -Direction Inbound -Action Allow -Protocol TCP -LocalPort 9000,8188
New-NetFirewallRule -DisplayName 'videochat-web' -Direction Inbound -Action Allow -Protocol TCP -LocalPort 8080
New-NetFirewallRule -DisplayName 'videochat-udp' -Direction Inbound -Action Allow -Protocol UDP -LocalPort 3478,'20000-20049','49160-49200'
New-NetFirewallRule -DisplayName 'videochat-client' -Direction Inbound -Action Allow -Program 'D:\Project\videochat\build\client\Debug\videochat_client.exe'
```

下文以开发机 Tailscale IP 为 `100.68.243.22` 为例(查询:`tailscale ip -4`;
换 IP 后要同步改 `janus.jcfg` 的 nat_1_1_mapping 和 `turnserver.conf` 的 external-ip 并重启容器)。

### 另一台电脑(Windows)

1. 装 Tailscale 并登录同一账号;
2. 拷贝整个 `build\client\Debug` 文件夹过去(依赖 DLL 齐全,无需装开发环境);
3. 登录页填:SFU `ws://100.68.243.22:8188` / Mesh `ws://100.68.243.22:9000`,
   ICE `turn:100.68.243.22:3478|demo|demo123`,与开发机同房间号即可互通。

### 安卓手机(浏览器 Web 客户端,无需装 App)

Web 客户端在 [web/](web/)(janus.js + 单页 HTML),与原生客户端走同一个 Janus,
桌面/手机/浏览器互通 —— 标准 WebRTC 的跨端能力。

1. 开发机托管页面(任选其一):

   ```powershell
   # 方式 A:Python 静态服务
   cd web; python -m http.server 8080
   # 方式 B:nginx 容器
   docker compose -f deploy\web\docker-compose.yml up -d
   ```

2. 手机装 Tailscale 并登录同一账号;
3. **一次性设置**:手机 Chrome 打开 `chrome://flags/#unsafely-treat-insecure-origin-as-secure`,
   填入 `http://100.68.243.22:8080`,选 Enabled 并重启 Chrome。
   (浏览器只允许 HTTPS 页面调用 getUserMedia 开摄像头,此开关把该地址加入白名单;
   正式部署应改用 HTTPS + wss)
4. 手机 Chrome 访问 `http://100.68.243.22:8080`,房间号与桌面端一致,
   点加入并授权摄像头/麦克风。
5. 桌面客户端用 **SFU 模式**进同一房间(Web 端走 Janus,Mesh 模式与它不互通)。

## 已实现功能

- 房间创建/加入/离开,成员列表实时同步
- 摄像头/麦克风采集,VP8/VP9 编解码,多人视频宫格(近正方形自适应布局)
- 摄像头/麦克风开关(track enable,不断连接)
- Mesh 与 SFU 两种拓扑;ICE 候选缓存、防 offer 冲突协商规则
- STUN/TURN 集成,断线指数退避自动重连(1/2/4/8/16s × 5 次)

## 文档

- [docs/DEV_PLAN.md](docs/DEV_PLAN.md) 分阶段开发计划与验收记录
- [docs/INTERVIEW.md](docs/INTERVIEW.md) 面试讲解:协议流程、关键决策、常见问题
