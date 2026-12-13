#!/usr/bin/env bash
# scripts/seed_ken_tiger.sh — 独立测试账号种子脚本（不写入 schema.sql 或服务端源码）
#
# 功能：走正常注册流程创建账号 ken（昵称：一缕清风），并通过内部服务令牌为该 uid 发放小老虎宠物（tiger）。
# 用法：
#   BASE_URL=http://127.0.0.1:8080 \
#   KEN_PASS='YourStrongPass123!' \
#   XYZTD_SERVICE_TOKEN='your-service-token' \
#   ./scripts/seed_ken_tiger.sh
set -euo pipefail

BASE_URL="${BASE_URL:-http://127.0.0.1:8080}"
KEN_PASS="${KEN_PASS:?请通过环境变量 KEN_PASS 提供测试密码}"
SVC_TOKEN="${XYZTD_SERVICE_TOKEN:?请通过环境变量 XYZTD_SERVICE_TOKEN 提供服务令牌}"
OP_ID="${OP_ID:-202612120001}"

echo "[seed] 1. 拉取服务端 RSA 公钥（spki base64 DER）..."
PUBKEY_JSON=$(curl -fsS "${BASE_URL}/api/pubkey")
PASS_ENC=$(python3 - "$PUBKEY_JSON" "$KEN_PASS" << 'PY'
import base64, json, os, subprocess, sys, tempfile, textwrap
spki_b64 = json.loads(sys.argv[1])["spki"].strip()
pem = "-----BEGIN PUBLIC KEY-----\n" + "\n".join(textwrap.wrap(spki_b64, 64)) + "\n-----END PUBLIC KEY-----\n"
pwd = sys.argv[2].encode("utf-8")
pub_path = None
try:
    with tempfile.NamedTemporaryFile("w", delete=False) as f:
        f.write(pem)
        pub_path = f.name
    ct = subprocess.check_output(
        ["openssl", "pkeyutl", "-encrypt", "-pubin", "-inkey", pub_path,
         "-pkeyopt", "rsa_padding_mode:oaep", "-pkeyopt", "rsa_oaep_md:sha256",
         "-pkeyopt", "rsa_mgf1_md:sha256"], input=pwd)
    print(base64.b64encode(ct).decode("ascii"))
finally:
    if pub_path and os.path.exists(pub_path):
        os.unlink(pub_path)
PY
)

echo "[seed] 2. 走正常注册接口创建账号 ken（昵称：一缕清风）..."
REG_RESP=$(curl -sS -X POST "${BASE_URL}/api/register" \
  -H "Content-Type: application/json" \
  -d "{\"account\":\"ken\",\"nickname\":\"一缕清风\",\"password_enc\":\"${PASS_ENC}\",\"sex\":1}")
echo "[seed] register response: ${REG_RESP}"

UID_VAL=$(python3 - "$REG_RESP" << 'PY'
import json, sys
d = json.loads(sys.argv[1])
print(d.get("uid", ""))
PY
)
if [[ -z "${UID_VAL}" ]]; then
  echo "[seed] 账号已存在，尝试通过 /api/login 获取 uid..."
  LOGIN_RESP=$(curl -fsS -X POST "${BASE_URL}/api/login" \
    -H "Content-Type: application/json" \
    -d "{\"account\":\"ken\",\"password_enc\":\"${PASS_ENC}\"}")
  UID_VAL=$(python3 - "$LOGIN_RESP" << 'PY'
import json, sys
print(json.loads(sys.argv[1])["uid"])
PY
)
fi
echo "[seed] ken uid = ${UID_VAL}"

echo "[seed] 3. 为 uid=${UID_VAL} 发放小老虎宠物（species_id=tiger，op_id=${OP_ID} 幂等）..."
curl -fsS -X POST "${BASE_URL}/api/internal/pets/grant" \
  -H "Content-Type: application/json" \
  -H "X-Service-Token: ${SVC_TOKEN}" \
  -d "{\"uid\":${UID_VAL},\"op_id\":${OP_ID},\"name\":\"小老虎\",\"species_id\":\"tiger\",\"attrs\":{\"coat\":\"orange_stripe\"}}"
echo ""
echo "[seed] 完成。验证公开列表：curl ${BASE_URL}/api/users/${UID_VAL}/pets"
