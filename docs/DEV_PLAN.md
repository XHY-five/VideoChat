# 多人音视频通话项目 —— 开发计划

## 项目目录结构（最终形态）

```
videochat/
├── CMakeLists.txt              # 顶层 CMake：聚合 server 与 client
├── docs/
│   └── DEV_PLAN.md             # 本开发计划
├── server/                     # 信令服务器（C++20 + Boost.Asio/Beast）
│   ├── CMakeLists.txt
│   ├── src/
│   │   ├── main.cpp            # 入口：端口解析、io_context 事件循环
│   │   ├── Message.h           # JSON 信令协议：消息类型与字段约定
│   │   ├── SignalingServer.h/.cpp  # TCP 监听 + 接受连接
│   │   ├── UserSession.h/.cpp      # 单个 WebSocket 会话：收发、协议分发
│   │   └── RoomManager.h/.cpp      # 房间管理：加入/离开/广播/定向转发
│   └── tests/
│       └── SignalingTestClient.cpp # 自动化测试客户端（两个用户模拟完整信令流程）
├── client/                     # Qt6 客户端（阶段 2 起）
│   ├── CMakeLists.txt
│   └── src/
│       ├── ui/                 # 登录、房间列表、视频宫格界面
│       ├── signaling/          # WebSocket 信令客户端
│       ├── rtc/                # libwebrtc 封装：采集、PeerConnection、渲染
│       └── media/              # FFmpeg 扩展：录制、截图、转码
└── deploy/                     # 阶段 4/5：Janus VideoRoom 与 coturn 配置
    ├── janus/
    └── coturn/
```

## 分阶段开发计划

| 阶段 | 目标 | 关键技术点 | 验收标准 |
|------|------|-----------|---------|
| **1. 信令服务器最小可运行版** | WebSocket 服务器：连接、加入/离开房间、成员广播、SDP/ICE 转发、断线清理 | Boost.Beast WebSocket、Boost.JSON、异步 IO、发送队列 | 测试客户端两个用户进同一房间，Offer/Answer/Candidate 正确转发 |
| **2. Qt 客户端骨架** | 登录界面 → 房间界面，接入信令服务器，成员列表实时刷新 | Qt6 Widgets、QWebSocket、JSON 协议对接 | 两个客户端实例进同一房间互相看到对方昵称 |
| **3. libwebrtc 1v1 通话** | 摄像头/麦克风采集，P2P PeerConnection，本地+远端视频渲染 | SDP 协商、ICE 收集、DTLS-SRTP、VideoSink 渲染到 Qt | 两台机器（或同机两实例）互相看到画面、听到声音 |
| **4. Janus SFU 多人会议** | 客户端作为 publisher 发布、subscriber 订阅，多人视频宫格 | Janus VideoRoom 协议、SFU 转发、多路解码渲染 | 3 个以上用户同房间互相可见 |
| **5. coturn NAT 穿透** | 部署 coturn，配置 STUN/TURN，跨网段通话 | ICE candidate 类型（host/srflx/relay）、TURN 中继 | 不同 NAT 后的两个客户端能建立通话 |
| **6. 体验完善** | 摄像头/麦克风开关、断线重连、用户离开处理、异常提示 | 信令重连状态机、track enable/disable | 断网 10 秒内恢复后自动重回房间 |
| **7. 扩展功能** | 屏幕共享、文字聊天、FFmpeg 录制/截图、网络质量统计 | getStats、RTCP 统计、FFmpeg muxing | 按功能逐项验收 |

每个阶段完成后先验收，确认通过再进入下一阶段。

## 验收记录(2026-07)

| 阶段 | 状态 | 备注 |
| ------ | ------ | ------ |
| 1. 信令服务器 | ✅ 通过 | 自动化测试客户端全流程验证 |
| 2. Qt 客户端骨架 | ✅ 通过 | Qt 6.9.3 msvc2022_64(aqt 安装,WebSockets 模块补装) |
| 3. libwebrtc 1v1 | ✅ 通过 | shiguredo m150 预编译库;/MT CRT 冲突用 C ABI DLL 隔离 |
| 4. Janus SFU | ✅ 通过 | Janus 1.1.4 Docker;DTLS×4 + media flowing 日志确认 |
| 5. coturn | ✅ 通过 | Allocate/CREATE_PERMISSION 成功;host 路径胜出后主动释放中继 |
| 6. 体验完善 | ✅ 完成 | 指数退避重连(1~16s×5)、摄像头占用提示、README/面试文档 |
| 7. 扩展功能 | ⬜ 待做 | 屏幕共享、聊天、FFmpeg 录制/截图、getStats 质量统计 |

已知限制:

- 同机多实例只有第一个能占用摄像头(DirectShow 独占);引擎已支持按序号选设备
  (`rtcStartLocalMedia(engine, cameraIndex)`),界面未暴露选择项。
- Janus 订阅用的是 legacy 'feed' API(1.x 兼容),未来可迁移 multistream。
- 换网络环境需同步改三处宿主机 IP(见 README)。
