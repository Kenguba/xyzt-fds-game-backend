#!/usr/bin/env bash
# 一键部署：在一台干净的 Ubuntu/Debian 机器上把 xyzt-fds-game-backend 装到可运行。
# 用法： sudo bash scripts/deploy.sh
# 做的事：装依赖 → 启动 PostgreSQL → 建用户/库（幂等）→ 编译后端。
set -euo pipefail
cd "$(dirname "$0")/.."

DB_USER="${XYZTD_DB_USER:-xyzt}"
DB_NAME="${XYZTD_DB_NAME:-xyzt}"
DB_PASS="${XYZTD_DB_PASS:?请先设置环境变量 XYZTD_DB_PASS（数据库密码不入仓）}"

echo "==> [1/4] 安装依赖（g++ / make / PostgreSQL / libpq）"
apt-get update -qq
apt-get install -y -qq g++ make postgresql libpq-dev curl >/dev/null

echo "==> [2/4] 启动 PostgreSQL"
(pg_ctlcluster 16 main start 2>/dev/null || service postgresql start 2>/dev/null || true)
sleep 1

echo "==> [3/4] 建用户与数据库（已存在则跳过）"
su postgres -c "psql -tAc \"SELECT 1 FROM pg_roles WHERE rolname='$DB_USER'\" | grep -q 1 || psql -c \"CREATE USER $DB_USER WITH PASSWORD '$DB_PASS';\""
su postgres -c "psql -tAc \"SELECT 1 FROM pg_database WHERE datname='$DB_NAME'\" | grep -q 1 || psql -c \"CREATE DATABASE $DB_NAME OWNER $DB_USER;\""

echo "==> [4/4] 编译后端"
make -C server

echo
echo "部署完成。启动服务："
echo "  cd $(pwd) && ./server/xyzt-server config/server.conf"
echo "表结构会在首次启动时按 db/schema.sql 自动建好。"
