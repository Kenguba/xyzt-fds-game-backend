#!/usr/bin/env bash
# 备份：把数据库 + 账本 + 配置打成一个迁移包。
# 用法： bash scripts/backup.sh    产物： backups/backup-<时间>.tar.gz
set -euo pipefail
cd "$(dirname "$0")/.."

DB_USER="${XYZTD_DB_USER:-xyzt}"
DB_NAME="${XYZTD_DB_NAME:-xyzt}"
export PGPASSWORD="${XYZTD_DB_PASS:?请先设置环境变量 XYZTD_DB_PASS（数据库密码不入仓）}"

TS="$(date +%Y%m%d-%H%M%S)"
WORK="backups/.tmp-$TS"
mkdir -p "$WORK"

pg_dump -h 127.0.0.1 -U "$DB_USER" -d "$DB_NAME" -Fc -f "$WORK/database.dump"
cp -f data/ledger.log "$WORK/ledger.log" 2>/dev/null || touch "$WORK/ledger.log"
cp -f config/server.conf "$WORK/server.conf"

tar -czf "backups/backup-$TS.tar.gz" -C "$WORK" .
rm -rf "$WORK"
echo "备份完成： backups/backup-$TS.tar.gz"
ls -la backups/
