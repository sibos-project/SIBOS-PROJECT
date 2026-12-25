# Developer and Host-Side Tools

<div align="center">

![Status](https://img.shields.io/badge/Status-Active-success?style=for-the-badge)
![Build](https://img.shields.io/badge/Build-Host%20syntax%20checks%20passed-success?style=for-the-badge)
![Platform](https://img.shields.io/badge/Platform-Linux%20%2F%20Host-blue?style=for-the-badge)

[![GitHub](https://img.shields.io/badge/GitHub-Repository-181717?style=for-the-badge&logo=github)](https://github.com/nurfaiz-nuh/SIBOS-PROJECT)

</div>

This directory contains host-side utilities used for local development, QEMU input, and optional certificate generation. These tools are not firmware components.

## Tool index

| File | Purpose | Requirements |
|---|---|---|
| `generate_web_cert.sh` | Generate a local CA and a device certificate, or renew the device certificate for a new IP | Bash and OpenSSL |
| `qemu_mouse_bridge.py` | Host-side mouse-input bridge for the QEMU display workflow | Python and the packages in `requirements-qemu-mouse.txt` |
| `requirements-qemu-mouse.txt` | Python dependency list for the QEMU mouse bridge | pip |

## Certificate helper

Initial local certificate generation:

```bash
./tools/generate_web_cert.sh <device-ip-address>
```

Renew only the server/leaf certificate while keeping the existing local CA:

```bash
./tools/generate_web_cert.sh --reissue-server <new-device-ip-address>
```

The helper writes output under `components/web_server/certs/`. The current firmware uses plain HTTP; generating certificates does not enable HTTPS by itself.

**Private-key handling:** never publish `ca.key` or `server.key`. These files are intentionally ignored by Git. Keep the CA signing key backed up securely and do not copy private keys into screenshots, logs, or public artifacts.

## QEMU mouse bridge

Install the declared Python dependency:

```bash
python3 -m pip install -r tools/requirements-qemu-mouse.txt
```

Run the helper's built-in usage information to see its current options:

```bash
python3 tools/qemu_mouse_bridge.py --help
```

The bridge is a development aid; it does not become part of the ESP32 firmware image.

Host-side validation: `qemu_mouse_bridge.py` passes Python bytecode compilation
and `generate_web_cert.sh` passes Bash syntax validation. A CLI/runtime check of
the mouse bridge also requires the declared `pynput` dependency; it was not
available in the current ESP-IDF Python environment, so live mouse forwarding
was not verified in this pass. Certificate generation was not run because it
writes local CA/server key material into the certificate directory.

## Documentation and safety

- Keep generated certificates and device-specific key material out of source control.
- Do not add local Python virtual environments or `__pycache__` contents.
- Update this file whenever a new maintained developer utility is added.
- Confirm command-line arguments from the script itself before copying commands into automation.

## Related documentation

- [HTTP server and authentication](../components/web_server/README.md)
- [Local certificate directory](../components/web_server/certs/README.md)
- [Display/QEMU port](../components/display/graphics/README.md)
