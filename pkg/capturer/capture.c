#include <capture.h>

// 全局配置指针
static app_config_t *g_conf = NULL;

static rd_kafka_t *rk;
static rd_kafka_topic_t *rkt;
static int run = 1;
static uint16_t g_actual_rx_rings = 1;  // 实际协商后的队列数

int init_dpdk(int argc, char **argv);  // 参数简化
int port_init(uint16_t port, struct rte_mempool *mbuf_pool);

// 初始化 Kafka
int init_kafka() {
    char errstr[512];
    char buf_val[16];
    rd_kafka_conf_t *conf = rd_kafka_conf_new();

    rd_kafka_conf_set(conf, "bootstrap.servers", g_conf->kafka_brokers, errstr, sizeof(errstr));

    // 动态配置
    snprintf(buf_val, sizeof(buf_val), "%d", g_conf->kafka_queue_max);
    rd_kafka_conf_set(conf, "queue.buffering.max.messages", buf_val, NULL, 0);

    snprintf(buf_val, sizeof(buf_val), "%d", g_conf->kafka_batch_num);
    rd_kafka_conf_set(conf, "batch.num.messages", buf_val, NULL, 0);

    // 固定配置 (推荐)
    rd_kafka_conf_set(conf, "queue.buffering.max.ms", "5", NULL, 0);
    rd_kafka_conf_set(conf, "compression.codec", "snappy", NULL, 0);

    rk = rd_kafka_new(RD_KAFKA_PRODUCER, conf, errstr, sizeof(errstr));
    if (!rk) {
        RTE_LOG(ERR, USER1, "Failed to create kafka producer: %s\n", errstr);
        return -1;
    }

    rkt = rd_kafka_topic_new(rk, g_conf->kafka_topic, NULL);
    if (!rkt) {
        RTE_LOG(ERR, USER1, "Failed to create topic object: %s\n",
                rd_kafka_err2str(rd_kafka_last_error()));
        rd_kafka_destroy(rk);
        return -1;
    }
    return 0;
}

void stop_capture() {
    run = 0;
}

// 工作线程
int lcore_worker(void *arg) {
    int queue_id = (int)(uintptr_t)arg;
    unsigned lcore_id = rte_lcore_id();

    RTE_LOG(INFO, USER1, "Lcore %u started processing Queue %d\n", lcore_id, queue_id);

    // 动态分配 mbufs 数组
    struct rte_mbuf **mbufs = malloc(sizeof(struct rte_mbuf *) * g_conf->burst_size);
    if (!mbufs) return -1;

    uint16_t nb_rx;
    uint64_t idle_count = 0;

    while (run) {
        // 使用配置的 burst_size
        nb_rx = rte_eth_rx_burst(0, queue_id, mbufs, g_conf->burst_size);

        if (nb_rx == 0) {
            rd_kafka_poll(rk, 0);
            if (g_conf->sleep_us > 0) {
                idle_count++;
                if (idle_count > g_conf->idle_threshold) {
                    usleep(g_conf->sleep_us);
                }
            }
            continue;
        }

        idle_count = 0;

        for (int i = 0; i < nb_rx; i++) {
            struct rte_mbuf *mbuf = mbufs[i];
            char *data = rte_pktmbuf_mtod(mbuf, char *);
            uint16_t len = rte_pktmbuf_data_len(mbuf);

            if (rd_kafka_produce(rkt, RD_KAFKA_PARTITION_UA, RD_KAFKA_MSG_F_COPY, data, len, NULL,
                                 0, NULL) == -1) {
                if (rd_kafka_last_error() == RD_KAFKA_RESP_ERR__QUEUE_FULL) {
                    rd_kafka_poll(rk, 0);
                }
            }
            rte_pktmbuf_free(mbuf);
        }
        rd_kafka_poll(rk, 0);
    }

    free(mbufs);
    return 0;
}

// 初始化 DPDK
int init_dpdk(int argc, char **argv) {
    bool is_vdev = (strstr(g_conf->device_name, "net_") != NULL ||
                    strstr(g_conf->device_name, "pcap") != NULL);
    char *env_no_huge = getenv("DPDK_NO_HUGE");
    bool force_no_huge = (env_no_huge && strcmp(env_no_huge, "1") == 0);

    char *eal_args[32];
    int idx = 0;

    eal_args[idx++] = strdup("capturer");
    eal_args[idx++] = strdup("--no-pci");

    eal_args[idx++] = strdup("-d");
    eal_args[idx++] = strdup("/app/libs");

    if (is_vdev) {
        eal_args[idx++] = strdup("--vdev");
    } else {
        eal_args[idx++] = strdup("-a");
    }
    eal_args[idx++] = strdup(g_conf->pci_addr);

    eal_args[idx++] = strdup("-l");
    eal_args[idx++] = strdup(g_conf->cpu_cores);

    if (is_vdev || force_no_huge) {
        eal_args[idx++] = strdup("--no-huge");
        eal_args[idx++] = strdup("--iova-mode=va");
        eal_args[idx++] = strdup("-m");
        char mem_str[16];
        snprintf(mem_str, sizeof(mem_str), "%d", g_conf->memory_mb);
        eal_args[idx++] = strdup(mem_str);
    }

    int ret = rte_eal_init(idx, eal_args);
    if (ret < 0) {
        fprintf(stderr, "Failed to init DPDK: %s\n", rte_strerror(-ret));
        return -1;
    }
    return 0;
}

int port_init(uint16_t port, struct rte_mempool *mbuf_pool) {
    struct rte_eth_conf port_conf = {
        .rxmode =
            {
                .mtu = RTE_ETHER_MAX_LEN,
                .mq_mode = RTE_ETH_MQ_RX_RSS,
            },
        .rx_adv_conf =
            {
                .rss_conf = {.rss_key = NULL,
                             .rss_hf = RTE_ETH_RSS_IP | RTE_ETH_RSS_UDP | RTE_ETH_RSS_TCP},
            },
    };

    struct rte_eth_dev_info dev_info;
    rte_eth_dev_info_get(port, &dev_info);

    g_actual_rx_rings = g_conf->rx_rings;  // 期望值

    if (dev_info.max_rx_queues < g_actual_rx_rings) {
        g_actual_rx_rings = dev_info.max_rx_queues;
        RTE_LOG(WARNING, USER1, "Downgrading RX rings to %u\n", g_actual_rx_rings);
    }

    if (g_actual_rx_rings < 2) {
        port_conf.rxmode.mq_mode = RTE_ETH_MQ_RX_NONE;
        port_conf.rx_adv_conf.rss_conf.rss_hf = 0;
    }

    int ret = rte_eth_dev_configure(port, g_actual_rx_rings, 1, &port_conf);
    if (ret != 0) return ret;

    for (int q = 0; q < g_actual_rx_rings; q++) {
        // 使用配置的队列长度 rx_queue_size
        if (rte_eth_rx_queue_setup(port, q, g_conf->rx_queue_size, rte_eth_dev_socket_id(port),
                                   NULL, mbuf_pool) < 0)
            return -1;
    }

    // 使用配置的队列长度 tx_queue_size
    if (rte_eth_tx_queue_setup(port, 0, g_conf->tx_queue_size, rte_eth_dev_socket_id(port), NULL) <
        0)
        return -1;

    ret = rte_eth_dev_start(port);
    if (ret < 0) return ret;
    rte_eth_promiscuous_enable(port);
    return 0;
}

// 主入口
char *start_capture(app_config_t *conf) {
    g_conf = conf;  // 保存配置到全局

    char *argv[] = {"capturer", NULL};
    if (init_dpdk(1, argv) < 0) return "Failed to init DPDK";
    if (init_kafka() != 0) return "Failed to init Kafka";

    struct rte_mempool *mbuf_pool =
        rte_pktmbuf_pool_create("MBUF_POOL", g_conf->mbuf_pool_size, g_conf->mbuf_cache_size, 0,
                                RTE_MBUF_DEFAULT_BUF_SIZE, rte_socket_id());

    if (!mbuf_pool) return "Cannot create mbuf pool";
    if (port_init(0, mbuf_pool) != 0) return "Cannot init port";

    unsigned lcore_id;
    int queue_id = 1;

    if (g_actual_rx_rings > 1) {
        RTE_LCORE_FOREACH_WORKER(lcore_id) {
            if (queue_id < g_actual_rx_rings) {
                rte_eal_remote_launch(lcore_worker, (void *)(uintptr_t)queue_id, lcore_id);
                queue_id++;
            }
        }
    }

    lcore_worker((void *)(uintptr_t)0);
    rte_eal_mp_wait_lcore();

    // Cleanup
    rd_kafka_flush(rk, 5000);
    if (rkt) rd_kafka_topic_destroy(rkt);
    if (rk) rd_kafka_destroy(rk);
    return "";
}

void get_capture_stats(capture_stats_t *stats) {
    if (!stats) return;
    struct rte_eth_stats eth_stats;
    int ret = rte_eth_stats_get(0, &eth_stats);
    if (ret == 0) {
        stats->rx_packets = eth_stats.ipackets;
        stats->rx_bytes = eth_stats.ibytes;
        stats->dropped_packets = eth_stats.imissed;
    }
    if (rk) stats->kafka_queue_len = (uint64_t)rd_kafka_outq_len(rk);
}