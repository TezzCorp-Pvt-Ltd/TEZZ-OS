# TEZZOS public preview

The hostname directories here mirror the Hostinger document roots under `domains/tezzcorp.com/public_html/<hostname>/`. Only the contents of the respective directory belong in that site's root. The shared hosting account also runs distinct corporate applications. Keep the parent directory, sibling services and hosting defaults unchanged.

| Host | Purpose |
| --- | --- |
| [OS](https://os.tezzcorp.com/) | Desktop overview. The desktop capture is from the 0.1.37 QEMU test. |
| [Updates](https://updates.tezzcorp.com/) | Human-readable release page and public JSON preview feed. |
| [Status](https://status.tezzcorp.com/) | Checks the website marker, release index and all four channel records from the visitor's browser. Network failures can be local. No incident history or continuous monitoring is implied. |
| [Downloads](https://download.tezzcorp.com/tezzos/v1/health.bin) | Binary health probe, immutable packages and chunks under /tezzos/v1/. |

## Preview feed

[Version 1](https://updates.tezzcorp.com/tezzos/v1/) serves `index.json`. Resolve the four relative JSON paths against that directory. Each channel has an x86_64 record with `state` set to `no_release`, `install_enabled` set to false and `release` set to null. No binary or installer is part of this deployment.

The index is unsigned discovery data. Never authorize executable downloads or installations from it. The [USB update guide](../docs/USB_UPDATES.md) describes signed stable releases, opt-in installation, boot confirmation and rollback. The initial public feed remains empty until a release is promoted. Treat an HTML challenge, redirect, network failure, unexpected content type or malformed document as a failed check.

## Changes and verification

- Keep a copy of live content outside public roots before replacing files. Compare remote hashes with the expected revision and stop on conflicts. Stage and rename individual files over authenticated SFTP. Publish assets before switching the HTML entry point. The original Hostinger default.php files remain in place.
- The three sites have independent copies of the mark and stylesheet. Keep them in sync. Use versioned asset names for changed CSS or JS because the host caches static assets. Include the per-site .htaccess files. They control directory indexes, caching and access for status checks.
- Check HTTPS from a fresh browser session. Confirm the actual page after any Hostinger browser check. Open the status page, try Check again, simulate a failed channel in a local test browser and verify recovery.
- Verify all five JSON documents from a non-browser HTTPS client. Check both the index URL and its directory alias. In the TEZZOS text reader, open the links manually. The live automatic status checks require a JavaScript-capable browser.
- To withdraw the initial preview, restore the saved document roots, removing only confirmed preview assets. Preserve any files added by other operators. Avoid editing the parent site's configuration.
