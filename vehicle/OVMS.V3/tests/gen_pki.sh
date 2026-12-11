#!/usr/bin/env bash
# Generate the EC P-256 test PKI for the MQTT/mTLS integration tests.
#
#   ca.crt / ca.key              test root CA
#   server.crt / server.key      broker certificate, SAN IP:10.0.2.2 +
#                                DNS:localhost (the QEMU slirp host address)
#   client.crt / client.key      the module's client certificate (mTLS)
#   otherca.crt/.key             a CA the module does NOT trust
#   clientbad.crt/.key           client certificate signed by the other CA
#   serverotherca.crt/.key       broker certificate the module does not trust
#   serverwrong.crt/.key         good-CA broker certificate with a wrong SAN
#   wsserver.crt/.key            self-signed webserver certificate
#
# EC P-256 keeps the mbedTLS handshake tolerable under QEMU TCG (~12 s);
# RSA-2048 handshakes take minutes. All certificates are valid ~15 years so
# the module clock is always inside the validity window.
#
# Usage: gen_pki.sh [output-dir]     (default: tests/work/pki)
set -eu

usage() {
  cat <<'EOF'
Generate the EC P-256 test PKI for the MQTT/mTLS integration suites.

Usage: gen_pki.sh [output-dir] [-h|--help|-?]

  output-dir      where the CA, server, client and webserver keys and
                  certificates are written (default tests/work/pki)
  -h, --help, -?  show this help
EOF
}

case "${1:-}" in
  -h|--help|-\?) usage; exit 0 ;;
esac

OUT=${1:-$(cd "$(dirname "$0")" && pwd)/work/pki}
mkdir -p "$OUT"
cd "$OUT"

subj() { openssl req -new -subj "$1" 2>/dev/null; }

openssl ecparam -name prime256v1 -genkey -noout -out ca.key 2>/dev/null
openssl req -new -x509 -key ca.key -sha256 -days 5500 \
  -subj "/C=AU/O=OVMS Test/CN=OVMS Test Root CA" -out ca.crt 2>/dev/null

openssl ecparam -name prime256v1 -genkey -noout -out server.key 2>/dev/null
openssl req -new -key server.key -subj "/C=AU/O=OVMS Test/CN=10.0.2.2" -out server.csr 2>/dev/null
printf "subjectAltName=IP:10.0.2.2,DNS:localhost\n" > server.ext
openssl x509 -req -in server.csr -CA ca.crt -CAkey ca.key -CAcreateserial \
  -days 5500 -sha256 -extfile server.ext -out server.crt 2>/dev/null

openssl ecparam -name prime256v1 -genkey -noout -out client.key 2>/dev/null
openssl req -new -key client.key -subj "/C=AU/O=OVMS Test/CN=ovms-qemu01" -out client.csr 2>/dev/null
openssl x509 -req -in client.csr -CA ca.crt -CAkey ca.key -CAcreateserial \
  -days 5500 -sha256 -out client.crt 2>/dev/null

openssl ecparam -name prime256v1 -genkey -noout -out otherca.key 2>/dev/null
openssl req -new -x509 -key otherca.key -sha256 -days 5500 \
  -subj "/C=AU/O=OVMS Test/CN=OVMS Other CA" -out otherca.crt 2>/dev/null

openssl ecparam -name prime256v1 -genkey -noout -out clientbad.key 2>/dev/null
openssl req -new -key clientbad.key -subj "/CN=ovms-bad" -out clientbad.csr 2>/dev/null
openssl x509 -req -in clientbad.csr -CA otherca.crt -CAkey otherca.key \
  -CAcreateserial -days 5500 -sha256 -out clientbad.crt 2>/dev/null

openssl ecparam -name prime256v1 -genkey -noout -out serverotherca.key 2>/dev/null
openssl req -new -key serverotherca.key -subj "/CN=10.0.2.2" -out serverotherca.csr 2>/dev/null
printf "subjectAltName=IP:10.0.2.2,DNS:localhost\n" > serverotherca.ext
openssl x509 -req -in serverotherca.csr -CA otherca.crt -CAkey otherca.key \
  -CAcreateserial -days 5500 -sha256 -extfile serverotherca.ext -out serverotherca.crt 2>/dev/null

openssl ecparam -name prime256v1 -genkey -noout -out serverwrong.key 2>/dev/null
openssl req -new -key serverwrong.key -subj "/CN=wrong.example" -out serverwrong.csr 2>/dev/null
printf "subjectAltName=DNS:wrong.example\n" > serverwrong.ext
openssl x509 -req -in serverwrong.csr -CA ca.crt -CAkey ca.key -CAcreateserial \
  -days 5500 -sha256 -extfile serverwrong.ext -out serverwrong.crt 2>/dev/null

openssl ecparam -name prime256v1 -genkey -noout -out wsserver.key 2>/dev/null
openssl req -new -key wsserver.key -subj "/CN=localhost" -out wsserver.csr 2>/dev/null
printf "subjectAltName=DNS:localhost,IP:127.0.0.1\n" > wsserver.ext
openssl x509 -req -in wsserver.csr -signkey wsserver.key -days 5500 -sha256 \
  -extfile wsserver.ext -out wsserver.crt 2>/dev/null

rm -f ./*.csr ./*.ext ./*.srl
echo "PKI written to $OUT:"
ls -1 "$OUT"
