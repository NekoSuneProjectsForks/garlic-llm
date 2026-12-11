# Model host for the lite packages

This serves the model files that the lite packages download at their first start, using nginx. It can also put them on the internet through a Cloudflare Tunnel. It runs with `docker compose` or in Dockge, on a PC or a Raspberry Pi 5 (ARM64).

## 1. The files

1. Extract the models from an official package:
   ```
   PkgTool.Core pkg_extract --passcode 00000000000000000000000000000000 app.pkg out
   ```
2. Copy the `.bin` files from `out/uroot/models/` into `models/` next to this file:

   | File | Size |
   |---|---|
   | `qwen3.5-9b-q4s.bin` | 4.32 GiB |
   | `qwen3.5-9b-mtp.bin` | 0.20 GiB |
   | `bonsai-2.5-27b-t1.bin` | 5.64 GiB |
   | `parakeet-v3-q4i.bin` | 0.33 GiB |
   | `nemotron-3.5-asr-q4i.bin` | 0.33 GiB |
   | `chatterbox-t3.bin` | 0.29 GiB |
   | `chatterbox-s3gen-mf.bin` | 0.09 GiB |

   That is about 11 GB in all.

At its first start the stack writes `models/manifest.json`, with each file's size and SHA-256, which the app checks the downloads against. Hashing 11 GB takes a minute or two, longer on a Pi. If you change the files, start it with `REBUILD=1` to make the manifest again.

## 2. Start it

```bash
cp .env.example .env    # put your tunnel token in it (step 3)
docker compose up -d
curl http://localhost:8088/health            # ok
curl http://localhost:8088/manifest.json
```

To use it in **Dockge**:
1. Make a stack and paste `docker-compose.yml`.
2. Put `nginx.conf` and the repository's `pc/make_model_manifest.py` in the stack's folder.
3. Set `MANIFEST_SCRIPT=./make_model_manifest.py` in its `.env`.

To serve it on your network only, delete the `cloudflared` service. The address is then `http://<this machine>:8088`.

## 3. Cloudflare Tunnel

1. In Cloudflare's dashboard, go to **Zero Trust → Networks → Tunnels → Create a tunnel** (type *Cloudflared*).
2. Copy the token from the install command it shows (the long value after `--token`) into `.env` as `TUNNEL_TOKEN`.
3. Under **Public hostname**, add one: for example `models.yourdomain.com`, service type **HTTP**, URL `web:80`.
4. Run `docker compose up -d`, then check `https://models.yourdomain.com/manifest.json` in a browser.

## 4. Point the console at it

On the PS4, make `/data/GarlicLLM/models_url.txt` (over FTP) with one line, your address with no `/` at the end:

```
https://models.yourdomain.com
```

Or use `http://192.168.1.x:8088` at home. That is faster, and it works on consoles whose certificates are too old for the site's.

The lite package then downloads from there at its first start.

- **HTTPS errors on the console:** if the log says an HTTPS request failed, turn off *Settings → Tools → Check HTTPS certificates*. You can also use the local `http://` address instead.
- **Big files:** nginx answers range requests, so the console resumes a download that stopped. Through Cloudflare, `SPLIT=1` serves 1.9 GB parts instead of whole files. Each part is then checked on its own, so a broken connection loses less. Splitting needs another 11 GB of space.
- **Cloudflare's rules:** Cloudflare's terms limit serving large files through its network on the free plan. This is fine for your own console. If you share the address widely, a GitHub release (the *Publish model files* workflow) or a Hugging Face repository is the better host.
