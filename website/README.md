# Website

The landing page and the guide. Two HTML files with everything inside, and a small server for the live part: visitors share one BloodSocket room and see each other.

```bash
bash website/start.sh
```

Then open <http://localhost:4000>. It needs Linux or WSL and Node.js 22. The pages also open as plain files, without the live part.

| File | Contents |
|---|---|
| `index.html` | Landing page |
| `docs.html` | Step by step guide |
| `server.mjs` | Serves the two pages and signs visitors into the room. No dependencies |
| `start.sh` | Starts BloodSocket and `server.mjs` with a temporary certificate and secret |

The two pages are online at <https://maraco91.github.io/BloodSocket/>. GitHub Pages publishes them again at every change on `main`, without the live part: that one needs a server of its own, and `server.mjs` explains its settings in the first lines.
