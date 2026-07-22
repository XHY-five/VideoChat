# 面试讲解手册

按"讲架构 → 讲协议流程 → 讲关键决策 → 应对追问"的顺序组织。

## 一、一分钟项目概述

> 用 C++ 从零实现的多人音视频通话:Qt6 客户端,libwebrtc 做媒体引擎,
> 自研 Boost.Beast 信令服务器,支持 P2P Mesh 和 Janus SFU 两种拓扑一键切换,
> coturn 提供 STUN/TURN 穿透。核心难点在 libwebrtc 的工程化集成(CRT 隔离的
> C ABI DLL)、SDP/ICE 协商的时序正确性,以及 Docker NAT 环境下 SFU 的部署。

## 二、完整媒体建立流程(以 SFU 模式为例)

1. **信令**:客户端 WebSocket(子协议 janus-protocol)连 Janus:
   `create session → attach videoroom → join(ptype=publisher)`
2. **发布**:本地 `CreateOffer(sendonly)` → `SetLocalDescription`(此刻 ICE 开始收集)
   → offer 经 `publish` 请求发给 Janus → Janus 回 answer → `SetRemoteDescription`
3. **订阅**:收到房间 publishers 列表/新增事件后,对每个 feed attach 独立 handle,
   `join(ptype=subscriber, feed=id)` → Janus 发 offer(sendonly) → 客户端回 answer(start)
4. **ICE**:双方 trickle 交换候选 → 连通性检查(STUN Binding)选出最优路径
5. **加密**:DTLS 握手 → 导出 SRTP 密钥 → RTP/RTCP 媒体流动
6. **渲染**:解码线程回调 VideoFrame → I420→ARGB(libyuv) → 跨 DLL C 回调
   → Qt QueuedConnection 切主线程 → QImage 绘制

Mesh 模式区别:第 1 步换成自研信令服务器,新加入者向每个既有成员发 offer
(不对称规则天然避免 offer 冲突/glare),媒体两两直连。

## 三、关键工程决策(最能体现深度的部分)

### 1. 为什么 libwebrtc 要封进独立 DLL?
预编译 libwebrtc(shiguredo m150)是 `/MT` 静态 CRT(用 `dumpbin /directives`
实测有 `/DEFAULTLIB:libcmt`),Qt 官方二进制是 `/MD`。两种 CRT 在同一模块混链
会有两套堆、两套 errno,链接冲突且运行期崩溃。方案:rtc_engine.dll 以 /MT
静态链 webrtc.lib,对外只暴露**纯 C ABI**;字符串跨边界即拷贝,内存所有权
不跨模块,回调线程约定清晰(全部在 WebRTC 内部线程触发,宿主负责切线程)。

### 2. Mesh vs SFU 怎么选?
- Mesh:N 人房间每人 N-1 路上行,上行带宽 O(N),4 人以上基本不可用;
  但零服务器媒体成本、延迟最低。
- SFU:每人 1 路上行,服务器只转发不转码(区别于 MCU 的合流转码,CPU 成本低)。
  Janus 对新订阅者用 PLI/FIR 向发布者要关键帧,fir_freq 定期刷新。
- 本项目两种都实现,登录页可切换,方便对比演示。

### 3. ICE 候选为什么要缓存?
信令是异步的:candidate 可能先于 offer/answer 到达对端。
`AddIceCandidate` 在 `SetRemoteDescription` 之前调用会失败——丢掉这些候选
就可能连不上(尤其只剩 TURN 候选可用时)。所以 PeerContext 里维护
pending 队列,远端描述设置成功后统一放行。(Janus 服务端也做了同样的事,
日志里的 "queueing this trickle as it got here before the SDP" 就是。)

### 4. JSON 数字精度坑
Janus 默认给 session/handle/feed 分配随机 uint64,超过 JSON double 的 2^53
精度会被截断,导致"订阅了一个不存在的 feed"。解法:publisher join 时客户端
自选 32 位随机 id。

### 5. Docker 跑 SFU 的 NAT 问题
容器在 Docker/WSL2 NAT 后,Janus 默认吐出的 ICE 候选是容器内网地址(172.x),
客户端永远连不通。必须:`nat_1_1_mapping=宿主机IP` + 显式映射 UDP 端口段,
且 `rtp_port_range` 与映射一致。coturn 同理(`external-ip`)。

### 6. 线程模型
- WebRTC 三线程:network(收发包)/worker(编解码)/signaling(API 与回调);
- 所有引擎回调在 WebRTC 线程触发 → C 回调蹦床深拷贝参数 →
  `QMetaObject::invokeMethod + QueuedConnection` 投递到 Qt 主线程;
- 视频帧:解码线程 I420→ARGB 转换复用缓冲区,QImage 深拷贝后跨线程。

## 四、协议速答

- **SDP**:媒体能力描述(编解码、方向 sendonly/recvonly、DTLS 指纹、ICE ufrag/pwd)。
  Offer/Answer 模型,Unified Plan 语义下每路媒体一个 m-line。
- **ICE**:host(网卡) / srflx(STUN 反射) / relay(TURN 中继)三类候选,
  两两配对做 STUN Binding 连通性检查,优先级 host > srflx > relay。
- **STUN vs TURN**:STUN 只问"我的公网映射地址",不碰媒体;TURN 中继所有流量,
  是对称 NAT 的兜底,必须认证(长期凭证 = username + MD5(user:realm:pass))。
- **DTLS-SRTP**:DTLS 握手交换密钥,SRTP 加密 RTP 载荷;证书指纹写在 SDP 里防中间人。
- **RTP/RTCP**:RTP 承载媒体(SSRC/seq/timestamp),RTCP 反馈(SR/RR/NACK/PLI/REMB)。
- **关键帧请求**:解码端丢参考帧后发 PLI,SFU 转给发布者触发 IDR。
- **PTS/DTS**:显示/解码时间戳,B 帧场景两者不同;WebRTC 实时链路无 B 帧。

## 五、常见追问及答法

**Q: 为什么不用 WebSocket 直接传音视频?**
TCP 队头阻塞:一个包丢了后面全部等待,实时性崩坏。RTP over UDP 允许丢包,
配合 NACK/FEC/抖动缓冲做有损恢复,延迟可控。

**Q: 摄像头画面从采集到对端显示经历了什么?**
DirectShow 采集(YUY2/NV12→I420) → AdaptedVideoTrackSource(按下游反压
丢帧/降分辨率) → VP8 编码(码率由 GCC 拥塞控制驱动) → RTP 打包 →
DTLS-SRTP 加密 → UDP → (SFU 转发) → 抖动缓冲重排 → 解码 → I420→ARGB → 渲染。

**Q: 断线重连怎么做的?**
连接层(QWebSocket disconnected)与协议层(服务器 error)分开;曾成功入房的
非主动断线触发指数退避重连(1/2/4/8/16s,5 次上限),重连成功后整个媒体会话
重建(旧 PeerConnection 全部销毁,重新协商)。入房成功清零计数。

**Q: 怎么扩展屏幕共享/录制?**
屏幕共享 = 换采集源(webrtc 桌面采集或 WGC),SDP 层面就是另一路视频轨;
录制 = SFU 侧 Janus 自带 record,或客户端用 FFmpeg 把解码后帧 mux 成 MP4。

## 六、演示脚本(5 分钟)

1. 启动 Janus + coturn 容器、信令服务器,开两个客户端。
2. Mesh 模式进房 → 展示互通 → `docker logs coturn` 讲 TURN Allocate 与释放。
3. 切 SFU 模式进房 → `docker logs janus` 讲 publisher/subscriber handle、
   DTLS 完成、"media is now flowing"。
4. 开关摄像头/麦克风(讲 track enable 发黑帧/静音,连接不断)。
5. 杀掉信令服务器再重启 → 展示指数退避自动重连回房。
