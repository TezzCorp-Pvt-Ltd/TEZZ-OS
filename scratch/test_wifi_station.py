"""Build and run the Wi-Fi station fixture with the same BearSSL sources as the kernel."""
import os
from pathlib import Path
import subprocess
import tempfile
import sys

root = Path(__file__).resolve().parents[1]
sources = "ec/ec_p256_m64 hash/sha2small int/i31_add int/i31_bitlen int/i31_decmod int/i31_decode int/i31_encode int/i31_iszero int/i31_modpow int/i31_montmul int/i31_muladd int/i31_sub int/i31_tmont int/i32_div32 hash/sha1 mac/hmac aead/ccm symcipher/aes_ct64 symcipher/aes_ct64_enc symcipher/aes_ct64_dec symcipher/aes_ct64_ctrcbc symcipher/aes_ct64_cbcdec".split()
with tempfile.TemporaryDirectory() as out:
    exe = Path(out, "station.exe")
    extra = []
    if "--dhcp" in sys.argv:
        generated = Path(out, "dhcp.c")
        compiler = os.environ.get("TEZZC", root.parent / "TEZZC/bin/tezzc.exe")
        subprocess.run([compiler, "buildir", "scratch/test_wifi_dhcp.tn", generated,
                        "--target", "hosted-c", "--freestanding"], cwd=root, check=True,
                       env=dict(os.environ, TEZZ_SDK_ROOT=str(root.parent)))
        source = generated.read_text()
        assert "int main(void)" in source
        generated.write_text(source.replace("int main(void)", "int run_dhcp(void)"))
        extra = ["-DWIFI_DHCP", generated]
    subprocess.run([os.environ.get("CC", "clang"), "-std=c11", "-O2", "-DBR_SSE2=0",
                    "-Ivendor/bearssl/inc", "-Ivendor/bearssl/src", "scratch/test_wifi_station.c", *extra,
                    *[f"vendor/bearssl/src/{name}.c" for name in sources],
                    *sorted(Path(root, "vendor/bearssl/src/codec").glob("*.c")), "-o", exe],
                   check=True, cwd=root)
    subprocess.run([exe], check=True, timeout=30)
