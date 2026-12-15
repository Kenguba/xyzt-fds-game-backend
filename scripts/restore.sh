#!/usr/bin/env bash
# 恢复/迁移：把一个备份包恢复到本机（会覆盖本机现有数据，只对空库或明确要覆盖时用）。
# 用法： bash scripts/restore.sh backups/backup-<时间>.tar.gz
set -euo pipefail
cd "$(dirname "$0")/.."

PKG="${1:?用法: restore.sh <备份包路径>}"
DB_USER="${XYZTD_DB_USER:-xyzt}"
DB_NAME="${XYZTD_DB_NAME:-xyzt}"
export PGPASSWORD="${XYZTD_DB_PASS:?请先设置环境变量 XYZTD_DB_PASS（数据库密码不入仓）}"

if pgrep -x xyzt-server >/dev/null; then
  echo "服务正在运行，先停掉它再恢复。" >&2
  exit 1
fi

WORK="$(mktemp -d)"
tar -xzf "$PKG" -C "$WORK"

echo "==> 恢复数据库（覆盖导入）"
pg_restore -h 127.0.0.1 -U "$DB_USER" -d "$DB_NAME" --clean --if-exists "$WORK/database.dump"

echo "==> 放回账本"
mkdir -p data
cp -f "$WORK/ledger.log" data/ledger.log

COUNT="$(psql -h 127.0.0.1 -U "$DB_USER" -d "$DB_NAME" -tAc 'SELECT count(*) FROM world_objects;')"
rm -rf "$WORK"
echo "恢复完成：world_objects 共 $COUNT 个物体。启动服务后按 文档/游戏开发文档/MIGRATION.md 第五节验收。"
