#!/bin/sh
# Disposable local TLS identity for the integration suite. Pass a new directory.
set -eu
umask 077
mkdir -- "$1"
cd -- "$1"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -days 1 \
    -subj /CN=KinetiK-test-CA -keyout ca.key -out ca.pem \
    -addext basicConstraints=critical,CA:TRUE -addext keyUsage=critical,keyCertSign,cRLSign
for service in client server; do
    openssl req -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -subj "/CN=$service" \
        -keyout "$service.key" -out "$service.csr"
    {
        echo 'basicConstraints=critical,CA:FALSE'
        echo 'keyUsage=critical,digitalSignature'
        echo "extendedKeyUsage=${service}Auth"
        if [ "$service" = server ]; then echo 'subjectAltName=DNS:localhost'; fi
    } > "$service.ext"
    openssl x509 -req -days 1 -in "$service.csr" -CA ca.pem -CAkey ca.key -CAcreateserial \
        -extfile "$service.ext" -out "$service.pem"
done
