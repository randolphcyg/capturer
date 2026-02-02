ARG TARGETARCH
ARG GO_VER=1.25.6
ARG DPDK_VER=25.11
ARG RDKAFKA_VER=2.13.0

# =============================================================================
# Stage 1: Builder
# =============================================================================
FROM m.daocloud.io/docker.io/ubuntu:24.04 AS dll-builder
ARG TARGETARCH
ARG GO_VER
ARG DPDK_VER
ARG RDKAFKA_VER

RUN sed -i 's@//.*archive.ubuntu.com@//mirrors.aliyun.com@g' /etc/apt/sources.list.d/ubuntu.sources && \
    sed -i 's@//.*security.ubuntu.com@//mirrors.aliyun.com@g' /etc/apt/sources.list.d/ubuntu.sources && \
    sed -i 's@//ports.ubuntu.com@//mirrors.aliyun.com@g' /etc/apt/sources.list.d/ubuntu.sources

RUN apt-get update && \
    apt-get install -y --no-install-recommends \
    build-essential clang pkg-config meson ninja-build wget \
    python3-pip python3-setuptools python3-wheel \
    libnuma-dev libpcap-dev libglib2.0-dev libssl-dev libsasl2-dev libzstd-dev \
    ca-certificates git && \
    python3 -m pip install --break-system-packages pyelftools && \
    rm -rf /var/lib/apt/lists/*

WORKDIR /opt

# Build Librdkafka
RUN wget https://github.com/confluentinc/librdkafka/archive/refs/tags/v${RDKAFKA_VER}.tar.gz -O src.tar.gz && \
    tar -xzf src.tar.gz --strip-components=1 && \
    ./configure --prefix=/usr/local && make -j$(nproc) && make install

# Build DPDK
RUN wget https://fast.dpdk.org/rel/dpdk-${DPDK_VER}.tar.xz && \
    tar -xf dpdk-${DPDK_VER}.tar.xz --strip-components=1 && \
    meson setup build -Dplatform=generic -Dtests=false && \
    ninja -C build install && ldconfig

RUN mkdir -p /app/libs /app/include/librdkafka /app/include/dpdk

RUN cp -r /usr/local/include/* /app/include/
RUN find /usr/local/lib -name "*.so*" -exec cp -d {} /app/libs/ \;

RUN mkdir -p /app/deps/pkgconfig && \
    find /usr/local/lib -name "*.pc" -exec cp {} /app/deps/pkgconfig/ \; && \
    sed -i 's|^prefix=/usr/local|prefix=/app/deps|g' /app/deps/pkgconfig/*.pc

RUN rm -rf /opt/*.tar.* /var/tmp/*

# =============================================================================
# Stage 2: Go Builder
# =============================================================================
FROM ubuntu:24.04 AS go-builder

RUN sed -i 's@//.*archive.ubuntu.com@//mirrors.aliyun.com@g' /etc/apt/sources.list.d/ubuntu.sources && \
    sed -i 's@//.*security.ubuntu.com@//mirrors.aliyun.com@g' /etc/apt/sources.list.d/ubuntu.sources && \
    sed -i 's@//ports.ubuntu.com@//mirrors.aliyun.com@g' /etc/apt/sources.list.d/ubuntu.sources

RUN apt-get update && \
    apt-get install -y --no-install-recommends \
    golang-go \
    build-essential clang pkg-config meson ninja-build wget \
    python3-pip python3-setuptools python3-wheel \
    libnuma-dev libpcap-dev libglib2.0-dev libssl-dev libsasl2-dev libzstd-dev \
    ca-certificates git && \
    python3 -m pip install --break-system-packages pyelftools && \
    rm -rf /var/lib/apt/lists/*

COPY --from=dll-builder /app/libs/ /app/libs/
COPY --from=dll-builder /app/include/ /app/include/

ENV PKG_CONFIG_PATH=/app/deps/pkgconfig:/usr/lib/pkgconfig

ENV CGO_ENABLED=1 \
    GOPROXY=https://goproxy.cn,direct \
    CGO_CFLAGS="-I/app/include -I/app/include/dpdk -I/app/include/librdkafka -msse4.2" \
    CGO_LDFLAGS="-L/app/libs -Wl,-rpath,/app/libs -lrte_mempool -lrte_log -lrte_eal -lrte_ethdev -lrte_mbuf -lrdkafka -lpcap -lglib-2.0 -lresolv -lpthread" \
    CGO_CFLAGS_ALLOW="-m.*"

WORKDIR /app
COPY go.mod go.sum ./
RUN go mod download
COPY . .

RUN go build -trimpath -ldflags="-s -w" -o /app/capturer ./cmd/main.go

# =============================================================================
# Stage 2: Runtime
# =============================================================================
FROM m.daocloud.io/docker.io/ubuntu:24.04 AS runtime
ENV TZ=Asia/Shanghai DEBIAN_FRONTEND=noninteractive

RUN sed -i 's@//.*archive.ubuntu.com@//mirrors.aliyun.com@g' /etc/apt/sources.list.d/ubuntu.sources && \
    sed -i 's@//.*security.ubuntu.com@//mirrors.aliyun.com@g' /etc/apt/sources.list.d/ubuntu.sources && \
    sed -i 's@//ports.ubuntu.com@//mirrors.aliyun.com@g' /etc/apt/sources.list.d/ubuntu.sources

RUN apt-get update && \
    apt-get install -y --no-install-recommends \
    libnuma1 libpcap0.8 libglib2.0-0 libssl3 libsasl2-2 libzstd1 \
    libatomic1 libibverbs1 ibverbs-providers \
    ca-certificates tzdata net-tools iproute2 && \
    ln -sf /usr/share/zoneinfo/Asia/Shanghai /etc/localtime && \
    apt-get clean && \
    rm -rf /var/lib/apt/lists/* /tmp/* /var/tmp/*

COPY --from=go-builder /app/capturer /app/capturer
COPY --from=dll-builder /app/libs/ /app/libs/

ENV LD_LIBRARY_PATH=/app/libs
WORKDIR /app
ENTRYPOINT ["/app/capturer"]