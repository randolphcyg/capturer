# Capturer - 高性能 DPDK 流量采集服务

Capturer 是一个基于 **Go + CGO + DPDK + librdkafka** 构建的高性能流量采集探针。它利用 DPDK 绕过内核直接从网卡收包（Zero-Copy rx），并将数据包封装后高效推送到 Kafka 集群。

## 核心特性
* **高性能收包**：支持 DPDK 物理网卡直通（vfio-pci）及多队列（RSS）负载均衡。
* **自适应环境**：同时支持 macOS/Docker 开发环境（net_pcap 驱动）和 Linux 生产环境。
* **高度可配置**：支持通过命令行参数动态调整 CPU 绑核、内存池大小、队列深度、Burst 大小等核心参数。
* **监控集成**：内置 PPS（包速率）、带宽、丢包率及 Kafka 积压监控。

服务说明：该服务与pkt_parer服务成对使用

## 🚀 快速开始

### 1.编译

**离线部署准备基础镜像**

```shell
# 构建
docker build -t capturer:latest . --platform linux/amd64
# 容器导出
docker save capturer:latest  | gzip > capturer.tar.gz
# 解压镜像
docker load -i capturer.tar.gz
```

### 2.启动服务 (场景化配置)
场景 A：Mac/Windows Docker 测试环境
- 驱动: net_pcap (虚拟网卡模拟)
- 限制: 不支持 RSS 多队列，不支持 Hugepages。
- 配置: 单核模式，小内存池。
```shell
docker run -d --name capturer_test \
  --privileged \
  --shm-size=512m \
  -e DPDK_NO_HUGE=1 \
  capturer:latest \
  \
  # --- 基础配置 ---
  -i "en0" \
  -pci "net_pcap0,iface=eth7" \
  -kafka "192.168.11.82:9092" \
  -topic "en0_capture" \
  \
  # --- DPDK 核心资源 ---
  -cores "0" \
  -mem 512 \
  \
  # --- 队列与并发 ---
  -rx-rings 1 \
  -rx-queue-size 1024 \
  -tx-queue-size 1024 \
  -burst 64 \
  \
  # --- 内存池优化 ---
  -pool-size 65535 \
  -pool-cache 256 \
  \
  # --- Kafka 生产调优 ---
  -kafka-batch 1000 \
  -kafka-queue 1000000 \
  \
  # --- 休眠策略 ---
  -sleep 0 \
  -idle-threshold 500
```

### 3.场景 B：Linux 生产环境 (高性能)
- 驱动: vfio-pci (物理网卡直通)
- 要求: 宿主机开启 Hugepages，绑定网卡驱动。
- 配置: 多核 RSS，大内存池，零休眠。

```shell
docker run -d --name capturer_prod \
  --privileged \
  --net=host \
  --restart=always \
  \
  # --- [关键] 硬件资源挂载 ---
  --cpuset-cpus="12-15" \
  -v /dev/hugepages:/dev/hugepages \
  -v /sys/bus/pci/devices:/sys/bus/pci/devices \
  -v /sys/kernel/mm/hugepages:/sys/kernel/mm/hugepages \
  -v /dev:/dev \
  \
  # --- 环境变量 ---
  -e DPDK_NO_HUGE=0 \
  \
  capturer:latest \
  \
  # --- 基础配置 ---
  -i "ens78" \
  -pci "0000:18:00.0" \
  -kafka "192.168.1.100:9092,192.168.1.101:9092" \
  -topic "prod_traffic_v1" \
  \
  # --- DPDK 核心资源 (必须与 cpuset 对应) ---
  -cores "12-15" \
  \
  # --- [关键] RSS 多队列并发 ---
  -rx-rings 4 \
  \
  # --- 队列深度 (加深以防止微突发丢包) ---
  -rx-queue-size 2048 \
  -tx-queue-size 1024 \
  -burst 128 \
  \
  # --- 内存池优化 (应对 Kafka 抖动) ---
  -pool-size 131071 \
  -pool-cache 512 \
  \
  # --- Kafka 生产调优 (高吞吐模式) ---
  -kafka-batch 2000 \
  -kafka-queue 1000000 \
  \
  # --- 极致性能 (拒绝休眠) ---
  -sleep 0 \
  -idle-threshold 0
```

------

## ⚙️ 参数配置说明

服务所有配置均通过命令行参数（Flags）传入。

### 1. 基础连接配置

| **参数**   | **类型** | **默认值**             | **说明**                                                                                                       |
|----------|--------|---------------------|--------------------------------------------------------------------------------------------------------------|
| `-i`     | string | `ens33`             | **逻辑接口名**。在日志中标识接口，或在虚拟驱动模式下作为 vdev 参数的一部分。                                                                  |
| `-pci`   | string | `0000:02:01.0`      | **[核心] 设备地址**。 • **生产环境**: 填写物理网卡 PCI 地址 (如 `0000:18:00.0`)。 • **测试环境**: 填写虚拟设备串 (如 `net_pcap0,iface=eth0`)。 |
| `-kafka` | string | `192.168.1.23:9092` | **Kafka 地址**。多个 Broker 用逗号分隔。                                                                                |
| `-topic` | string | *默认同 `-i`*          | **Kafka Topic**。接收流量数据的 Topic 名称。                                                                            |

### 2. DPDK 核心资源

| **参数**      | **类型** | **默认值** | **说明**                                                                                              |
|-------------|--------|---------|-----------------------------------------------------------------------------------------------------|
| `-cores`    | string | `0-3`   | **[核心] CPU 绑核列表** (EAL `-l` 参数)。 • 必须与 `docker --cpuset-cpus` 分配的核对应。 • 示例: `0` (单核), `12-15` (4核)。 |
| `-mem`      | int    | `512`   | **预分配内存 (MB)**。 • 仅在 `DPDK_NO_HUGE=1` (非大页) 模式下生效。 • 生产环境开启大页后此参数被忽略。                               |
| `-rx-rings` | int    | `4`     | **接收队列数量 (RSS)**。 • **生产环境**: 建议设置为使用的 CPU 核心数 (如 4) 以启用多核并发。 • **测试环境**: 必须设为 `1` (虚拟驱动不支持 RSS)。   |

### 3. 性能深度调优

| **参数**           | **类型** | **默认值** | **生产建议**   | **说明**                                                |
|------------------|--------|---------|------------|-------------------------------------------------------|
| `-pool-size`     | int    | `65535` | `131071`   | **MBUF 内存池大小**。决定了能缓冲多少个包。Kafka 积压严重或流量突发时，调大此值可防止丢包。 |
| `-pool-cache`    | int    | `256`   | `512`      | **内存池每核缓存**。每个 CPU 核心独占的 MBUF 缓存大小，避免频繁锁竞争。           |
| `-burst`         | int    | `64`    | `64`~`128` | **单次收包批量**。单次轮询从网卡读取的最大包数。                            |
| `-rx-queue-size` | int    | `1024`  | `2048`+    | **网卡接收队列深度**。硬件网卡的 Ring Buffer 大小，越大越能抗微突发流量。         |
| `-tx-queue-size` | int    | `1024`  | `1024`     | **网卡发送队列深度**。                                         |

### 4. 生产/休眠策略

| **参数**            | **类型** | **默认值**   | **说明**                                                                                                 |
|-------------------|--------|-----------|--------------------------------------------------------------------------------------------------------|
| `-sleep`          | int    | `0`       | **空闲休眠时间 (us)**。 • **生产环境**: 强烈建议设为 `0` (独占 CPU 轮询)，任何休眠都可能导致高并发丢包。 • **测试环境**: 可设为 `100` 以降低 CPU 占用率。 |
| `-idle-threshold` | int    | `1000`    | **空闲阈值**。连续多少次轮询未收到包后才进入休眠 (仅当 `-sleep > 0` 时有效)。                                                      |
| `-kafka-batch`    | int    | `1000`    | **Kafka 批量发送数**。攒够多少条消息才发送到 Broker。调大可提高吞吐，调小降低延迟。                                                     |
| `-kafka-queue`    | int    | `1000000` | **本地队列最大长度**。librdkafka 本地缓存的消息数量。防止 Kafka 故障时内存无限增长。                                                  |

------

## 🛠️ 生产环境准备 (Host 设置)

在部署生产容器前，需要在 Linux 宿主机上完成以下操作：

### 1. 开启 Hugepages (大页内存)

DPDK 强依赖大页内存以减少 TLB Miss。

```bash
# 分配 1024 个 2MB 大页 (共 2GB)
echo 1024 > /sys/kernel/mm/hugepages/hugepages-2048kB/nr_hugepages

# 挂载 hugetlbfs
mkdir -p /dev/hugepages
mount -t hugetlbfs nodev /dev/hugepages

```

### 2. 绑定网卡驱动 (vfio-pci)

将网卡控制权从内核移交给 DPDK。

```bash
# 1. 加载驱动
modprobe vfio-pci

# 2. 查看网卡 PCI 地址 (假设是 0000:02:05.0)
lspci | grep Ethernet

# 3. 解绑原驱动并绑定 vfio-pci
dpdk-devbind.py -u 0000:02:05.0
dpdk-devbind.py -b vfio-pci 0000:02:05.0

# 4. 验证
dpdk-devbind.py -s

```

---

## 📊 性能指标日志

服务运行时会定期打印性能日志：

```text
2026/01/21 16:17:13 INFO Performace Metrics pps=376 bandwidth_mbps=2.45 kafka_backlog=3 total_dropped=47 recent_dropped=0
2026/01/21 16:17:18 INFO Performace Metrics pps=10585 bandwidth_mbps=727.51 kafka_backlog=356 total_dropped=10734 recent_dropped=10687
2026/01/21 16:17:23 INFO Performace Metrics pps=99750 bandwidth_mbps=7164.28 kafka_backlog=546 total_dropped=90883 recent_dropped=80149
2026/01/21 16:17:28 INFO Performace Metrics pps=102077 bandwidth_mbps=7215.45 kafka_backlog=908 total_dropped=165049 recent_dropped=74166
2026/01/21 16:17:33 INFO Performace Metrics pps=110737 bandwidth_mbps=7647.23 kafka_backlog=660 total_dropped=238631 recent_dropped=73582
2026/01/21 16:17:38 INFO Performace Metrics pps=117353 bandwidth_mbps=7959.94 kafka_backlog=711 total_dropped=291627 recent_dropped=52996
2026/01/21 16:17:43 INFO Performace Metrics pps=115216 bandwidth_mbps=7837.05 kafka_backlog=1069 total_dropped=340747 recent_dropped=49120
2026/01/21 16:17:48 INFO Performace Metrics pps=100015 bandwidth_mbps=6965.96 kafka_backlog=3 total_dropped=398221 recent_dropped=57474
2026/01/21 16:17:53 INFO Performace Metrics pps=377 bandwidth_mbps=2.48 kafka_backlog=3 total_dropped=398221 recent_dropped=0
```

* **pps**: 当前每秒处理包数。
* **bandwidth_mbps**: 当前处理带宽 (Mbps)。
* **kafka_backlog**: Kafka 本地发送队列积压数 (积压过高会导致丢包)。
* **total_dropped**: 累计网卡丢包数 (imissed)。
* **recent_dropped**: 最近 5 秒内的丢包数 (用于实时告警)。