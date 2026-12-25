# Generated TLS material (local only)

<div align="center">

![Status](https://img.shields.io/badge/Status-Planned-orange?style=for-the-badge)
![Build](https://img.shields.io/badge/Build-Not%20used%20by%20HTTP-lightgrey?style=for-the-badge)
![ESP--IDF](https://img.shields.io/badge/ESP--IDF-v6.1-blue?style=for-the-badge&logo=espressif)
![Target](https://img.shields.io/badge/Target-ESP32--S3-orange?style=for-the-badge&logo=espressif)

[![GitHub](https://img.shields.io/badge/GitHub-Repository-181717?style=for-the-badge&logo=github)](https://github.com/nurfaiz-nuh/SIBOS-PROJECT)
[![ESP-IDF Docs](https://img.shields.io/badge/ESP--IDF-Documentation-E7352C?style=for-the-badge&logo=espressif)](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/)

</div>

This directory is reserved for local certificate-generation output for a future HTTPS version. The certificate-generation helper exists, but the current firmware does not initialize an HTTPS server or load these certificates.

Run `tools/generate_web_cert.sh <device-ip-address>` to create a local CA and a device certificate, or use `--reissue-server <new-ip>` to renew the device certificate with the existing CA.

Generated files are ignored by Git. Never publish `ca.key` or `server.key`. Keep the CA signing key private and backed up securely. The public certificate files are also kept out of the source repository because they identify a particular development network/device.

The current firmware uses plain HTTP on port 80 and does not require any file in this directory. The absence of HTTPS is an intentional current scope limitation, not a build failure. Do not mark HTTPS as verified until the server-side TLS configuration, certificate loading, hostname/IP validation, and browser handshake are implemented and tested.
