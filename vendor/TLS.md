# TLS sources and trust roots

The freestanding x86-64 build includes headers and the 64 client translation units used from [BearSSL](https://www.bearssl.org/gitweb/?p=BearSSL;a=commit;h=7bea48e5e850ab4cafbe68d3765cdaba13a86d6f) at revision `7bea48e5e850ab4cafbe68d3765cdaba13a86d6f`. See the [MIT license](bearssl/LICENSE.txt). The kernel supplies the clock and RDRAND seed. The build disables BearSSL's platform RNG and optional AES-NI and SSE2 paths. The [client](../drivers/https.c) enables TLS 1.2 with ephemeral ECDH, AES-GCM or ChaCha20-Poly1305, and RSA or ECDSA verification.

The [Intel 8265 station](../drivers/wifi_rsn.h) also uses five BearSSL units for SHA-1, CCM and AES decryption and counter mode. They are built separately from the HTTPS client configuration.

[roots.h](roots.h) contains the subject and public key of each of the 113 [Mozilla roots extracted by curl](https://curl.se/docs/caextract.html) on December 3, 2026. The table is distributed under [MPL 2.0](MPL-2.0.txt). It does not carry Firefox-specific root constraints. Certificate revocation and Certificate Transparency checks are unavailable. Use public test pages without private data.

To refresh the table, review a new [CA extract](https://curl.se/ca/cacert.pem) and compare its [published SHA-256](https://curl.se/ca/cacert.pem.sha256). With the Python cryptography package installed, run `python tools/tls_anchors.py cacert.pem EXPECTED_SHA256 vendor/roots.h`. Check the resulting table, update this note and rebuild the kernel. Ordinary builds use only the checked-in table.
