#ifndef CAPTURE_H
#define CAPTURE_H

#include <rdkafka.h>
#include <rte_common.h>
#include <rte_eal.h>
#include <rte_errno.h>
#include <rte_ethdev.h>
#include <rte_launch.h>
#include <rte_lcore.h>
#include <rte_log.h>
#include <rte_mbuf.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

// 配置结构体
typedef struct {
    char *device_name;    // 接口名 (如 eth0)
    char *pci_addr;       // PCI 地址
    char *kafka_brokers;  // Kafka 地址
    char *kafka_topic;    // Kafka Topic
    char *cpu_cores;      // DPDK EAL -l 参数 (如 "0-3" 或 "12-15")

    int memory_mb;        // DPDK -m 参数 (仅在 no-huge 模式有效)
    int rx_rings;         // 期望的队列数 (RSS)
    int rx_queue_size;    // 接收队列长度 (如 1024)
    int tx_queue_size;    // 发送队列长度
    int burst_size;       // 单次收包数量 (如 64)
    int mbuf_pool_size;   // 内存池大小 (如 65535)
    int mbuf_cache_size;  // 内存池缓存 (如 256)

    int kafka_batch_num;  // Kafka 批量大小
    int kafka_queue_max;  // Kafka 缓冲队列大小
    int idle_threshold;   // 空闲阈值
    int sleep_us;         // 休眠时间
} app_config_t;

// 统计结构体
typedef struct {
    uint64_t rx_packets;
    uint64_t rx_bytes;
    uint64_t dropped_packets;
    uint64_t kafka_queue_len;
} capture_stats_t;

// 函数声明
char *start_capture(app_config_t *conf);
void stop_capture();
void get_capture_stats(capture_stats_t *stats);

#endif