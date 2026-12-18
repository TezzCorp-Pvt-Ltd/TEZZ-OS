# Networking from compiled TezzNative

TEZZOS 0.1.26 uses `TEZZ/lib/bare_net.tn` and `TEZZ/lib/bare_http.tn` from the parent TezzNative SDK checkout. Build with both repositories present and updated. The desktop browser and HTTP parser are TezzNative. Drivers and BearSSL TLS still use C hooks. TEZ1 console bundles cannot import these modules.

## Use the desktop event loop

The compositor calls `bare_net.poll(now)` with monotonic milliseconds while networking is enabled. The browser calls `bare_http.poll(now)`. A standalone build must supply the NIC and TLS hooks declared in `bare_net.tn`, drive both poll functions and use a monotonic clock. Avoid blocking the input loop.

Reserve channel zero for the browser. Only one HTTP exchange can own it at a time. Starting a new one replaces the previous request. This example is intended to be integrated into a compiled client that owns channel zero.

```tn
import "bare_net"
import "bare_http"

fn begin(now:int) -> int:
    if bare_net.info(0) != 3 || bare_http.busy(): ret -1
    ret bare_http.get("https://example.com/",now)

fn update(now:int) -> int:
    bare_net.poll(now)
    bare_http.poll(now)
    if bare_http.busy(): ret 0
    if !bare_http.success(): ret -1
    ret bare_http.status_code()
```

Start once, then call `update` from each tick. On completion inspect the HTTP status before consuming `bare_http.data()` and `bare_http.size()`. Use the byte count for binary content. Copy any data you need before starting another request. `status()` returns display text. `verified_https()` requires a finished, verified HTTPS exchange. `stop()` cancels the transfer.

| API | Behavior |
| --- | --- |
| `get(url,now)` | GET with bounded redirects and chunk decoding |
| `head(url,now)` | HEAD with an empty body, including when the server advertises a large resource |
| `form_encode(value,dst,cap)` | Encode a field name or value into a caller-owned byte buffer. Returns bytes excluding NUL, or −1 on failure. |
| `post_form(url,fields,now)` | Send an already encoded string such as `q=tezz+os&limit=3` |
| `post_json(url,json,now)` | Send a caller-provided JSON string. Serialization and schema validation belong to the caller. |

The URL limit is 255 bytes. POST bodies are limited to 512 bytes. The response buffer is 1 MiB including headers and framing. Keep combined headers under 8 KiB. The parser accepts up to four interim responses and follows up to four redirects. HTTPS downgrades are blocked. For POST, 301, 302 and 303 continue with GET. A 307 or 308 needs an explicit new request. HTTPS needs a DNS name, valid UTC clock and a working hardware randomness source. TLS 1.3, HTTP/2, response decompression and general-purpose cookies are pending.

## Additional TCP and UDP clients

Use slots 1 through 3 for independent requests. Pass a host pointer and byte count, a packed IPv4 address or zero for DNS A resolution, a port, a payload pointer and byte count, and monotonic milliseconds. A new request on a busy slot cancels the old exchange.

```tn
fn echo(now:int) -> int:
    unsafe:
        ret bare_net.udp_request(1,"peer" as *u8,4,0x0a000001,7000,"echo" as *u8,4,now)
```

The example assumes your own echo service at 10.0.0.1 on UDP port 7000. `channel_start` uses the same arguments for TCP. `channel_start6` omits the IPv4 argument and accepts a link-local IPv6 literal for TCP. The request size is 1 to 1024 bytes.

Check `channel_busy(slot)` followed by `channel_ready(slot)`. Read `channel_data(slot)` with `channel_size(slot)` or inspect `channel_status(slot)` on failure. Release the ready flag with `channel_consume(slot)`. Use `channel_cancel(slot)` to stop waiting. UDP sends the payload once after address resolution and waits up to six seconds for one reply from that peer and port. Applications should decide when a retry is appropriate. This API does not provide listeners, routed IPv6, AAAA lookup or datagram streaming.

## Browser test

Press **F5**, then **Ctrl+L** and enter a hostname or explicit URL. Bare DNS names use HTTPS. **Ctrl+S** saves a nonempty 2xx response of up to 64 KiB as a new numbered file under `/home`. The file contains the decoded response body only. It does not include linked resources. Use **Sync** if home is persistent. Browser layout supports text, links, a limited CSS subset and selected literal `document.write` expressions. Full DOM, scripting and interactive forms remain future work.

The implementation follows a subset of [HTTP semantics](https://www.rfc-editor.org/rfc/rfc9110.html) and [HTTP/1.1 framing](https://www.rfc-editor.org/rfc/rfc9112.html). For executable examples see `scratch/test_native_network.tn`, `scratch/test_network_channels.tn`, `scratch/test_wifi_station.py --dhcp` and `scratch/test_download_vm.py build/test026/tezzos.iso`.
