package capturer

/*
#cgo pkg-config: glib-2.0
#include "capture.h"
*/
import "C"
import (
	"fmt"
	"unsafe"
)

// Config 对应 C 端的 app_config_t
type Config struct {
	Interface    string
	PciAddr      string
	KafkaBrokers string
	KafkaTopic   string
	CpuCores     string // e.g. "0-3"

	MemoryMB      int
	RxRings       int
	RxQueueSize   int
	TxQueueSize   int
	BurstSize     int
	MbufPoolSize  int
	MbufCacheSize int

	KafkaBatchNum int
	KafkaQueueMax int
	IdleThreshold int
	SleepUs       int
}

type Stats struct {
	RxPackets     uint64
	RxBytes       uint64
	Dropped       uint64
	KafkaQueueLen uint64
}

func GetStats() Stats {
	var cStats C.capture_stats_t
	C.get_capture_stats(&cStats)
	return Stats{
		RxPackets:     uint64(cStats.rx_packets),
		RxBytes:       uint64(cStats.rx_bytes),
		Dropped:       uint64(cStats.dropped_packets),
		KafkaQueueLen: uint64(cStats.kafka_queue_len),
	}
}

func StartLivePacketCapture(cfg Config) error {
	// 将 Go 结构体转换为 C 结构体
	var cConf C.app_config_t

	// 字符串转换 (需要手动 free)
	cIfName := C.CString(cfg.Interface)
	cPciAddr := C.CString(cfg.PciAddr)
	cBrokers := C.CString(cfg.KafkaBrokers)
	cTopic := C.CString(cfg.KafkaTopic)
	cCores := C.CString(cfg.CpuCores)

	defer func() {
		C.free(unsafe.Pointer(cIfName))
		C.free(unsafe.Pointer(cPciAddr))
		C.free(unsafe.Pointer(cBrokers))
		C.free(unsafe.Pointer(cTopic))
		C.free(unsafe.Pointer(cCores))
	}()

	cConf.device_name = cIfName
	cConf.pci_addr = cPciAddr
	cConf.kafka_brokers = cBrokers
	cConf.kafka_topic = cTopic
	cConf.cpu_cores = cCores

	// 数值转换
	cConf.memory_mb = C.int(cfg.MemoryMB)
	cConf.rx_rings = C.int(cfg.RxRings)
	cConf.rx_queue_size = C.int(cfg.RxQueueSize)
	cConf.tx_queue_size = C.int(cfg.TxQueueSize)
	cConf.burst_size = C.int(cfg.BurstSize)
	cConf.mbuf_pool_size = C.int(cfg.MbufPoolSize)
	cConf.mbuf_cache_size = C.int(cfg.MbufCacheSize)
	cConf.kafka_batch_num = C.int(cfg.KafkaBatchNum)
	cConf.kafka_queue_max = C.int(cfg.KafkaQueueMax)
	cConf.idle_threshold = C.int(cfg.IdleThreshold)
	cConf.sleep_us = C.int(cfg.SleepUs)

	// 启动
	errMsg := C.start_capture(&cConf)

	if C.strlen(errMsg) != 0 {
		return fmt.Errorf("capture failed: %s", C.GoString(errMsg))
	}
	return nil
}

func StopCapture() {
	C.stop_capture()
}
