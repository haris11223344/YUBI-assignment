FROM ubuntu:24.04 AS builder

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    cmake \
    ninja-build \
    pkg-config \
    python3 \
    python3-pip \
    perl \
    git \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

RUN pip3 install --no-cache-dir --break-system-packages conan==2.35.0

WORKDIR /app
COPY conanfile.py CMakeLists.txt ./
COPY src ./src
COPY tests ./tests
COPY benchmarks ./benchmarks
COPY scripts ./scripts

RUN conan profile detect --force \
    && conan install . --build=missing -s build_type=Release -s compiler.cppstd=20 \
       -c tools.cmake.cmaketoolchain:generator=Ninja \
    && cmake --preset conan-release -DBUILD_TESTING=OFF -DBUILD_BENCHMARKS=ON \
    && cmake --build build/Release -j --target yubi_server yubi_benchmarks

FROM ubuntu:24.04 AS runtime

RUN apt-get update && apt-get install -y --no-install-recommends \
    libstdc++6 \
    ca-certificates \
    curl \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY --from=builder /app/build/Release/yubi_server /usr/local/bin/yubi_server
COPY --from=builder /app/build/Release/yubi_benchmarks /usr/local/bin/yubi_benchmarks
COPY scripts/migrations /app/scripts/migrations

ENV YUBI_HTTP_HOST=0.0.0.0 \
    YUBI_HTTP_PORT=8080 \
    YUBI_MIGRATIONS_DIR=/app/scripts/migrations

EXPOSE 8080

HEALTHCHECK --interval=10s --timeout=3s --start-period=10s --retries=5 \
    CMD curl -sf http://127.0.0.1:8080/health || exit 1

CMD ["yubi_server"]

