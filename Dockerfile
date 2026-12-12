# xyzt-fds-game-backend 两段式镜像
# 编译段：gcc:14（C++23）+ libpq-dev + libsodium-dev（Argon2id）+ libssl-dev（RSA-OAEP）+ libzstd-dev；
# 运行段：只装可执行文件与必需运行库（libsodium23 / libssl3 / libzstd1 与之对应）。
# 程序与运行环境进容器；数据（data/）与前端（frontend/）不进镜像，
# 由 docker-compose.yml 从宿主机目录挂载（前端只读，改文件刷新即生效）。

FROM gcc:14 AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends libpq-dev libsodium-dev libssl-dev libzstd-dev \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY server/ server/
RUN make -C server clean && make -C server

FROM debian:trixie-slim
RUN apt-get update \
 && apt-get install -y --no-install-recommends libpq5 libsodium23 libssl3 libzstd1 libstdc++6 ca-certificates \
 && rm -rf /var/lib/apt/lists/* \
 && useradd --system --uid 10001 --home-dir /app xyzt
WORKDIR /app
COPY --from=build /src/server/xyzt-server /app/xyzt-server
COPY config/ /app/config/
COPY db/ /app/db/
RUN mkdir -p /app/data /app/frontend && chown -R xyzt:xyzt /app
USER xyzt
EXPOSE 8080
# 数据库连接串与 RSA 私钥路径只经环境变量注入，不写进镜像（见 文档/隐私与密钥.md）；
# 私钥文件部署时在服务器生成（600、属主须容器用户可读），只读挂载到该路径。
ENV XYZTD_PG_CONNINFO="" XYZTD_SERVICE_TOKEN="" XYZTD_RSA_PRIVATE_KEY_FILE=""
ENTRYPOINT ["/app/xyzt-server", "config/server.conf"]
