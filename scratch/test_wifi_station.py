"""Build and run the Wi-Fi station fixture with the same BearSSL sources as the kernel."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
sources = "hash/sha1 mac/hmac aead/ccm symcipher/aes_ct64 symcipher/aes_ct64_enc symcipher/aes_ct64_dec symcipher/aes_ct64_ctrcbc symcipher/aes_ct64_cbcdec".split()
with tempfile.TemporaryDirectory() as out:
    exe = Path(out, "station.exe")
    subprocess.run([os.environ.get("CC", "clang"), "-std=c11", "-O2", "-DBR_SSE2=0",
                    "-Ivendor/bearssl/inc", "-Ivendor/bearssl/src", "scratch/test_wifi_station.c",
                    *[f"vendor/bearssl/src/{name}.c" for name in sources],
                    *sorted(Path(root, "vendor/bearssl/src/codec").glob("*.c")), "-o", exe],
                   check=True, cwd=root)
    subprocess.run([exe], check=True, timeout=30)
