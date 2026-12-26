#!/usr/bin/env bash
set -euo pipefail

OUT_DIR="${1:-certs}"
CERT_FILE="${OUT_DIR}/cert.pem"
KEY_FILE="${OUT_DIR}/key.pem"

if ! command -v openssl >/dev/null 2>&1; then
  echo "Error: openssl is not installed." >&2
  exit 1
fi

mkdir -p "$OUT_DIR"

if [[ -f "$CERT_FILE" || -f "$KEY_FILE" ]]; then
  echo "Warning: overwriting existing files in ${OUT_DIR}/"
fi

openssl req -x509 -newkey rsa:2048 -nodes \
  -keyout "$KEY_FILE" \
  -out "$CERT_FILE" \
  -days 365 \
  -subj "/CN=localhost" \
  -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"

echo ""
echo "Generated:"
echo "  Certificate: ${CERT_FILE}"
echo "  Private key: ${KEY_FILE}"
echo ""
echo "Run the example server over HTTPS:"
echo "  NOMOS_TLS_CERT=${CERT_FILE} NOMOS_TLS_KEY=${KEY_FILE} ./build/nomos_example"
