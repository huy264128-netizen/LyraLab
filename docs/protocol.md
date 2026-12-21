# 标准流协议

Desktop 与 Helper 使用基于标准流的 MaoTL 二进制 RPC。General 的 [protocol.hpp](../General/include/LyraLab/protocol.hpp) 定义共享的 C++ 命令类型， [protocol.cpp](../General/src/protocol.cpp) 提供协议编码辅助函数。[transport.hpp](../General/include/LyraLab/transport.hpp) 封装 MaoTL 的 Reader 和 Sender。rpc_channel 管理命令 ID、序列化、分发及异步响应。

## 消息格式

- Helper 从 stdin 读取二进制请求，通过 stdout 返回二进制响应。日志和诊断信息写入 stderr。
- 每帧开头是 4 字节小端 uint32_t，表示包含包头的总字节数。最大帧长度为 65,536 字节。
- 包头之后是 MaoTL serde 序列化的 RPC 请求或响应。两端使用配套构建的命令定义和原生 serde 编码约定。
- 请求 ID、命令 ID、错误码以及载荷长度均使用 uint64_t。serde 按原生字节序编码这些字段。
- 可以在同一标准流上连续发送多个请求。请求 ID 用于关联响应。

| 偏移 | 长度 | 请求 | 响应 |
| --- | --- | --- | --- |
| 0 | 4 字节 | 帧总长度 | 帧总长度 |
| 4 | 8 字节 | request_id | request_id |
| 12 | 8 字节 | command_id | error_code |
| 20 | 8 字节 | content 长度 | content 长度 |
| 28 | 可变 | 序列化参数 | 序列化返回值 |

Desktop 和 Helper 由同一份命令命名空间初始化 RPC 分发表。增删命令、改变成员顺序或类型可能影响协议兼容性。

## ping

```cpp
namespace lyra::commands {
struct Ping {
    using result_type = std::string;
    result_type execcmd() { return "pong"; }
};
}
```

Ping 命令的默认 ID 为 0，参数载荷为空，请求帧为 28 字节。返回值是带 8 字节长度前缀的字符串 `pong`，响应帧为 40 字节。

客户端示例：

```cpp
lyra::RpcChannel client;
auto ping = client.bind<lyra::commands::Ping>();
auto call = ping();
lyra::RpcTransport transport;
transport.enqueue(call.bytes);
transport.writeTo(process);

// 收到标准输出数据时：
transport.readFrom(process);
std::vector<std::byte> scratch;
if (auto packet = transport.popPacket()) {
    client.receive(lyra::rpcPayload(*packet, scratch));
    auto result = call.result.get();
}
```

Helper 直接通过原生 read 读取 Reader 的 Block，不等待填满整个 Block。每次提交实际读入的字节后，提取完整 Packet，通过 rpc.dispatch 执行命令，并将准备好的响应交给 Sender。Linux 使用 writev 批量发送当前已提交的响应。

单块 Packet 直接借用原有内存解包；跨块 Packet 在业务消费时复制到可复用的连续缓冲区。Packet 支持移动到其他线程，业务线程在自己的 scratch 缓冲区中整理数据。目前 Ping 在 Helper 主循环内执行，异步业务线程可以在此接口上继续扩展。

## Qt 异步 RPC 客户端

[async_rpc.hpp](../General/include/LyraLab/async_rpc.hpp) 中的 `AsyncRpcProcess<Channel>` 是模板结构体，管理 QProcess、RpcTransport、请求 ID、Qt future 和超时。Desktop 只需绑定命令并交给 QFutureWatcher：

```cpp
lyra::AsyncRpcProcess<lyra::RpcChannel> helper(helperPath());
auto ping = helper.bind<lyra::commands::Ping>();

QFutureWatcher<std::string> watcher;
QObject::connect(&watcher, &QFutureWatcher<std::string>::finished,
                 &watcher, [&] {
    const auto result = watcher.result();
    // 更新界面。
});
watcher.setFuture(ping());
```

调用时如果 Helper 尚未运行，自动异步启动并暂存请求。Linux 下由 [process_io.cpp](../General/src/linux/process_io.cpp) 创建两组匿名管道，通过 QProcess::setChildProcessModifier 绑定子进程的 stdin 和 stdout。父进程仅将自己的管道端设为非阻塞，子进程继续使用阻塞标准流，stderr 转发到 Desktop 的 stderr。QSocketNotifier 通知客户端可读或可写，原生 read 直接填充 MaoTL Reader 的 Block，writev 发送 Sender 提供的缓冲区，并按实际写入量消费数据。遇到 EAGAIN 时保留未发送数据，等待下一次写通知。Windows 和 Android 仍由 QProcess 的 readyReadStandardOutput 信号驱动接收，使用原有 Qt 缓冲路径。

只有 MaoTL 的结果已经完成，才会读取其 std::future 并完成对应 QPromise；因此事件循环无需等待结果。可在同一客户端并发提交多个请求，响应按 ID 独立匹配。

`call(command, timeout)` 和 `call(commandId, command, timeout)` 分别支持默认及动态命令 ID，默认超时 3 秒。每个请求独立超时，超时后的迟到响应被忽略。连接错误、输出 EOF 或进程退出会使未完成的 future 报错；进程结束时尝试接收剩余的完整响应。Linux 管道关闭时解除事件通知并释放文件描述符，写端遭遇 EPIPE 时将错误传给调用者。`stop()` 异步终止进程。客户端及 QProcess 由同一个 Qt 线程使用；调用和响应处理不需要业务线程等待，退出或重新配置时才执行有限等待回收子进程。Qt future 的本地取消或超时不会撤回已经排队或发送的 RPC 请求。

## 错误与退出约定

| RPC 错误码 | 含义 |
| --- | --- |
| 0 | 执行成功 |
| 1 | 未知或禁用命令 |
| 2 | 参数解码失败 |
| 3 | 命令执行或结果编码失败 |

非零错误码通过 `maotl::rpc_error` 传递给客户端的 future。

| Helper 退出码 | 含义 |
| --- | --- |
| 0 | 正常读取至 EOF |
| 1 | 标准流打开、读取或写入失败 |
| 2 | 非法帧长度、帧截断或外层 RPC 消息无效 |

Windows 下 Helper 将 stdin 和 stdout 切换为二进制模式。所有平台均由 MaoTL Reader 处理半包和粘包。

## General 接口

| 接口 | 职责 |
| --- | --- |
| `lyra::RpcChannel` | 共享命令集合的 MaoTL RPC 通道 |
| `lyra::bytes()` | 将 Qt 字节视图适配为 serde 的 byte span |
| `lyra::frame()` | 生成 4 字节小端长度头和 RPC 载荷 |
| `lyra::frameSize()` | 读取并校验帧长度 |
| `lyra::RpcTransport` | `RpcTransportImpl` 的 MaoTL 反射别名，管理连接的 Reader、Sender、帧长度校验和已提交字节 |
| `lyra::AsyncRpcProcess<Channel>` | Qt 异步子进程 RPC 调用、响应关联和超时管理 |
| `lyra::rpcPayload()` | 借用单块 Packet 或按需将跨块 Packet 整理为连续载荷 |
| `lyra::takeFrame()` | 连续 Qt 字节数组的辅助分帧接口，用于测试及旧协议基准 |

涉及协议、分帧和反射调用的改动需要补充对应测试，并保持请求 ID、帧长度限制以及 stdout 的协议专用约定。

## Block 大小配置

MaoTL 的网络模块通过模板选择 Block 大小，其默认别名使用 4096 字节。LyraLab 固定依赖的 MaoTL 版本已支持该模板接口，默认配置为 16 KiB，可以修改 CMake 参数选择其他大小，例如：

```sh
cmake -S . -B build -G Ninja -DLYRALAB_RPC_BLOCK_SIZE=4096
```

Block 大小是构建配置，大小不同的端点仍可互通。Helper 的每次读取量限制在 65,536 字节以内，帧长度检查保持有效。

## 性能对比

可以直接测量 Desktop 使用的异步客户端。下列模式预热 1,024 次，以每批 1 和 128 条 Ping 分别测试 5 轮，每轮 20,000 条。在旧版及新版客户端源码上使用相同构建选项编译该基准，并传入同一个 Helper 可执行文件，即可比较两种 I/O 路径。

```sh
cmake --build build --target stdio_benchmark
./build/bin/stdio_benchmark ./build/bin/LyraLabHelper --async-client
```

本次 Linux 测量使用 GCC 16.2.1、Qt 6.12.1、16 KiB Block 和相同的默认 CMake 构建选项（未指定 Release）。基准的客户端与 Helper 保持一致，仅在 Linux 原生管道实现和 Windows/Android 使用的 QProcess 缓冲实现之间切换，取五轮中位数。

| Ping 场景 | QProcess 缓冲实现 | Linux 原生管道 |
| --- | ---: | ---: |
| 单次往返延迟 | 13.26 µs | 11.62 µs |
| 128 条请求批量吞吐 | 15.76 万次/s | 18.46 万次/s |

该结果仅覆盖本机无参数 Ping 的异步客户端负载。

`stdio_benchmark` 使用真实的 QProcess 与 Helper 进程，包含客户端构造请求、序列化、传输、Helper 分发、客户端解码和结果校验。基准不包含进程启动时间。旧 JSON-RPC Helper 应使用迁移前源码单独编译保留。

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target Helper stdio_benchmark
./build-release/bin/stdio_benchmark /path/to/old/LyraLabHelper \
    ./build-release/bin/LyraLabHelper
```

以下为引入 MaoTL Reader/Sender 前的 JSON-RPC 与二进制 RPC 基准。实测环境为 Linux x86_64、AMD Ryzen AI 9 HX 370、GCC 16.2.1 和 Qt 6.12.1，双方均使用 Release 构建。每种协议每轮先预热 1,024 次，再测试 20,000 次请求，共五轮，取中位数。

| Ping 场景 | JSON-RPC | MaoTL RPC | 加速比 |
| --- | ---: | ---: | ---: |
| 单次往返延迟 | 6.82 µs | 3.47 µs | 1.97× |
| 128 条请求批量吞吐 | 30.5 万次/s | 213.9 万次/s | 7.02× |
| 请求及响应平均总字节数 | 89.1 | 68 | 减少 23.7% |

批量吞吐场景先写入 128 个独立请求帧，再连续读取并校验所有响应。结果针对当前无参数 Ping，不能直接外推到大规模载荷或耗时业务方法。


Block RPC 实现也可以与之前连续缓冲的二进制 Helper 比较：

```sh
./build-release/bin/stdio_benchmark /path/to/old-binary/LyraLabHelper     ./build-release/bin/LyraLabHelper --binary-baseline
```

在相同 Linux、GCC 16.2.1、Qt 6.12.1 Release 环境下，使用 16 KiB Block，五轮各 20,000 次 Ping，取中位数。两端客户端分别采用旧连续缓冲与新 RpcTransport。

| Ping 场景 | 连续缓冲 RPC | Block RPC |
| --- | ---: | ---: |
| 单次往返延迟 | 3.89 µs | 3.28 µs |
| 128 条请求批量吞吐 | 231.5 万次/s | 180.3 万次/s |

Block RPC 在这一小包负载下降低了单次往返延迟，但批量吞吐也受到 Block 引用管理和 QProcess 内部缓冲的影响。当前测试未包含多线程业务移交的收益。

## 池化块链的 I/O 移交基准

`io_benchmark` 单独测试实际匿名管道上的读取、分帧、跨线程移交和释放。写入线程发送预先生成的帧，接收线程负责分包，业务线程独立消费，并保留最近 128 个 Packet。三种策略使用相同的 64 条批量队列，最多排队 8 批：

- `contiguous-copy`：连续接收缓冲区分包，将 Payload 复制到独立拥有的内存后移交。
- `direct-packet`：先读长度头，再分配独立且未预清零的 Payload 内存直接读取，然后移动所有权。
- `pooled-blocks`：read 直接填充 MaoTL Reader 的 Block，移动完整 Packet，业务线程分段访问并归还共享块。

该基准只统计网络载荷独立分配与内存池数量，队列元数据分配不在此计数中；所有策略均包含线程同步和真实管道 I/O。

```sh
cmake -S . -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DLYRALAB_RPC_BLOCK_SIZE=16384
cmake --build build-release --target io_benchmark
./build-release/bin/io_benchmark
./build-release/bin/io_benchmark --scan
```

普通模式检查段长度与边界字节，`--scan` 另外对全部载荷字节计算校验和。测试不进行 serde 解包，因此可以独立观察池化块链自身的 I/O 表现。

### 16 KiB Block 测量结果

Linux x86_64，AMD Ryzen AI 9 HX 370，GCC 16.2.1 Release，按轮次轮换策略顺序，五轮取中位数。系统默认匿名管道容量为 64 KiB。

边界检查模式的吞吐：

| 载荷 | 连续缓冲复制（万包/s） | 独立包直接读（万包/s） | 池化块链（万包/s） |
| ---: | ---: | ---: | ---: |
| 256 B | 740.1 | 329.2 | 1412.9 |
| 4 KiB | 167.0 | 130.7 | 172.0 |
| 32 KiB | 20.2 | 18.8 | 23.0 |

完整载荷扫描模式的吞吐：

| 载荷 | 连续缓冲复制（万包/s） | 独立包直接读（万包/s） | 池化块链（万包/s） |
| ---: | ---: | ---: | ---: |
| 256 B | 494.4 | 295.5 | 1268.6 |
| 4 KiB | 179.6 | 109.8 | 153.0 |
| 32 KiB | 21.1 | 18.1 | 21.0 |

边界检查模式中的内存操作：

| 载荷与包数 | 连续缓冲复制移交的字节数（含压紧） | 连续缓冲独立载荷分配次数 | 池化块链载荷复制 / 分配 | 池化 Pool 数 |
| --- | ---: | ---: | ---: | ---: |
| 256 B × 100,000 | 25.8 MB | 100,000 | 0 / 0 | 1 |
| 4 KiB × 25,000 | 115.29 MB | 25,000 | 0 / 0 | 1 |
| 32 KiB × 4,096 | 167.72 MB | 4,096 | 0 / 0 | 2 |

独立包直接读同样避免移交复制，但每个包仍独立分配，并需要单独读取长度头及载荷。池化方案在 256 B 小包场景的主要收益来自消除逐包载荷分配并保留批量读取，较大包情况下分段遍历、原子引用管理、线程调度及管道带宽会影响总体吞吐。池化块链减少的是用户态的额外复制和载荷分配，内核到用户态的 read 传输成本仍然存在。
