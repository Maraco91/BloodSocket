# The BloodSocket trailer

<div align="center"><picture><source srcset="preview.avif" type="image/avif"><img src="poster.jpg" width="800" alt="The trailer, without sound"></picture></div>

27 seconds at 1920×1080 and 60 frames per second, made with [Bloodshot](https://github.com/anomalyco/bloodshot), the film studio written in Blood. Picture and sound come from these files alone: no stock footage, no samples.

Every number on screen is in [`benchmarks/results/network.csv`](../benchmarks/results/network.csv):

| On screen | In the results |
|---|---|
| 865, 961, 6,189, 6,988 and 7,556 MiB | `machine_memory_MiB` with 100,000 clients. BloodSocket is the row "as in Docker" |
| 8.7x less memory than Laravel Reverb | 7,556 / 865 |
| 0.35 seconds | `median_ms`, 352.61: the time until the last of 100,000 clients has the message. The red wave takes exactly that long |
| 40,000,000 messages, zero lost | 4 runs × 100 events × 100,000 clients |

The levels in the glasses are to scale, and the crowd is made of exactly 100,000 figures.

## Make it again

It needs a graphics card with ray tracing. On an RTX 3080 Ti the simulation takes about 20 minutes and the film about an hour.

```sh
# Next to the folder of BloodSocket
git clone https://github.com/anomalyco/bloodshot && cd bloodshot
git checkout d38ad2d
./scripts/bloodshot setup

cp -r ../bloodsocket/trailer/bloodsocket ../bloodsocket/trailer/bloodsocket_splash src/examples/flagship/
./scripts/bloodshot build bloodsocket_splash && ./target/bloodsocket_splash
./scripts/bloodshot build bloodsocket && ./target/bloodsocket -o trailer.mp4
```

On Windows, run the same commands in Git Bash, with `source target/win/env.sh` before the two programs.

| File | Contents |
|---|---|
| `bloodsocket/main.blood` | The five scenes and their titles |
| `bloodsocket/shapes.blood` | The drop, the glasses, the crowd |
| `bloodsocket/clock.blood` | When things happen, and the numbers |
| `bloodsocket/score.blood` | The soundtrack |
| `bloodsocket_splash/main.blood` | The simulation of the splash |
| `package.blood` | Keeps these files out of the checks of the server, which do not know Bloodshot |
