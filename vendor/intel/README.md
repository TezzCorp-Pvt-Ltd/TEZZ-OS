# Intel controller firmware

Keep [Intel's redistribution notice](LICENCE.iwlwifi-firmware) with the images. Boot assembly includes these files as binary data.

The Bluetooth files are unmodified from the [Debian firmware-iwlwifi package](https://packages.debian.org/trixie/all/firmware-iwlwifi/download), [version 20250410-2](https://deb.debian.org/debian/pool/non-free-firmware/f/firmware-nonfree/firmware-iwlwifi_20250410-2_all.deb). The package SHA-256 is `ec0e18c0214abb1402b244c41e8f6769ffb3f4d75486536c007c5bef95f08cf5`.

| File | SHA-256 |
| --- | --- |
| ibt-12-16.sfi | 75b8b8cc10abd616a96066bce9ce62be80ebc293d6a4e9a0a11c3ecc5d3ca373 |
| ibt-12-16.ddc | 3ca252ad20e8f76d6d906536bf9e5abe6654c657183584a48e90a0dcf40ac4d5 |
| iwlwifi-8265-36.ucode (existing Wi-Fi image) | 1336afcd028ed094d1fe33893c84c273bb5711be52970040344a75a12f276d56 |

The Bluetooth loader checks the USB ID and controller version before sending firmware. Development references include [Intel Bluetooth boot handling](https://github.com/torvalds/linux/blob/v6.6/drivers/bluetooth/btintel.c) and [Bluetooth USB transport](https://github.com/torvalds/linux/blob/v6.6/drivers/bluetooth/btusb.c).
