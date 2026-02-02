package main

import (
	"context"
	"flag"
	"fmt"
	"log/slog"
	"os"
	"os/signal"
	"syscall"
	"time"

	"capturer/pkg/capturer"
)

// 基础配置
var ifName = flag.String("i", "ens33", "Interface name (vdev mode)")
var pciAddr = flag.String("pci", "0000:02:01.0", "PCI address")
var kafkaAddr = flag.String("kafka", "192.168.1.23:9092", "Kafka brokers")
var topic = flag.String("topic", "", "Kafka topic (default: same as interface name)")

// DPDK 核心配置 (关键)
var cpuCores = flag.String("cores", "0-3", "DPDK EAL core mask (e.g. 0-3 for 4 cores)")
var memoryMB = flag.Int("mem", 512, "DPDK memory in MB (only for no-huge mode)")
var rxRings = flag.Int("rx-rings", 4, "Number of RX queues (RSS)")

// 性能调优参数 (Advanced)
var rxQueueSize = flag.Int("rx-queue-size", 1024, "RX queue size (1024-4096)")
var txQueueSize = flag.Int("tx-queue-size", 1024, "TX queue size")
var burstSize = flag.Int("burst", 64, "Burst size per poll")
var mbufPoolSize = flag.Int("pool-size", 65535, "Mbuf pool size")
var mbufCacheSize = flag.Int("pool-cache", 256, "Mbuf pool cache size")

// Kafka 调优
var kafkaBatch = flag.Int("kafka-batch", 1000, "Kafka batch num messages")
var kafkaQueueMax = flag.Int("kafka-queue", 1000000, "Kafka local queue max messages")

// 休眠策略
var sleepUs = flag.Int("sleep", 0, "Sleep us when idle (0 recommended for prod)")
var idleThreshold = flag.Int("idle-threshold", 1000, "Polls before sleeping")

func monitorMetrics(ctx context.Context) {
	ticker := time.NewTicker(5 * time.Second)
	defer ticker.Stop()
	var lastStats capturer.Stats
	lastTime := time.Now()

	for {
		select {
		case <-ctx.Done():
			return
		case now := <-ticker.C:
			currentStats := capturer.GetStats()
			timeDiff := now.Sub(lastTime).Seconds()
			if timeDiff <= 0 {
				continue
			}

			rxDiff := float64(currentStats.RxPackets - lastStats.RxPackets)
			byteDiff := float64(currentStats.RxBytes - lastStats.RxBytes)
			droppedDiff := currentStats.Dropped - lastStats.Dropped

			pps := rxDiff / timeDiff
			mbps := (byteDiff * 8) / 1000000.0 / timeDiff

			slog.Info("Metrics",
				"pps", int(pps),
				"mbps", fmt.Sprintf("%.2f", mbps),
				"kafka_lag", currentStats.KafkaQueueLen,
				"dropped_total", currentStats.Dropped,
				"dropped_recent", droppedDiff,
			)
			lastStats = currentStats
			lastTime = now
		}
	}
}

func main() {
	flag.Parse()

	// 默认 Topic
	if *topic == "" {
		*topic = *ifName
	}

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	// 构建配置
	cfg := capturer.Config{
		Interface:     *ifName,
		PciAddr:       *pciAddr,
		KafkaBrokers:  *kafkaAddr,
		KafkaTopic:    *topic,
		CpuCores:      *cpuCores,
		MemoryMB:      *memoryMB,
		RxRings:       *rxRings,
		RxQueueSize:   *rxQueueSize,
		TxQueueSize:   *txQueueSize,
		BurstSize:     *burstSize,
		MbufPoolSize:  *mbufPoolSize,
		MbufCacheSize: *mbufCacheSize,
		KafkaBatchNum: *kafkaBatch,
		KafkaQueueMax: *kafkaQueueMax,
		IdleThreshold: *idleThreshold,
		SleepUs:       *sleepUs,
	}

	go func() {
		slog.Info("Starting capture with config", "config", fmt.Sprintf("%+v", cfg))
		if err := capturer.StartLivePacketCapture(cfg); err != nil {
			slog.Error("Capture failed", "err", err)
			cancel()
		}
	}()

	go monitorMetrics(ctx)

	// 等待信号
	sigChan := make(chan os.Signal, 1)
	signal.Notify(sigChan, syscall.SIGINT, syscall.SIGTERM)
	select {
	case <-sigChan:
	case <-ctx.Done():
	}

	slog.Info("Stopping...")
	capturer.StopCapture()
}
