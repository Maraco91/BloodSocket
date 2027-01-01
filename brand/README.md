# Brand

BloodSocket is small, quick and does one thing. It should look like it: big letters, one colour, nothing extra.

<div align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="name-dark.svg"><img src="name-light.svg" width="520" alt="BloodSocket"></picture></div>

## Logo

The drop is a socket: the two slots are where you plug in. They are also its eyes.

| File | Use it |
|---|---|
| [`name-dark.svg`](name-dark.svg), [`name-light.svg`](name-light.svg) | First choice, on a dark or a light background. At least 100 pixels wide |
| [`mark.svg`](mark.svg) | Where the name does not fit. At least 16 pixels high. The slots are holes, so it works on any plain background |
| [`icon.svg`](icon.svg) | Square places, such as a profile picture |
| [`banner.webp`](banner.webp) | Top of a page |
| [`social.png`](social.png) | The picture of a shared link |

- **Keep the drop inside the name.** A plain red drop in front of red letters is the logo of [Blood](https://github.com/anomalyco/blood), the language, which is another project.
- Leave room around it, at least half a drop on every side.
- Do not stretch, tilt, outline or recolour it.
- In a sentence, write BloodSocket, with a capital B and a capital S.

## Colours

<div align="center"><img src="colors.svg" width="800" alt="Night #0a0a0a, Bone #f2f2f2, Ash #a6a6a6, Blood #dc1f3a, Fresh #ff4d63"></div>

| Colour | For |
|---|---|
| Night | Backgrounds |
| Bone | Text on Night |
| Ash | Notes on Night, and everything that is not BloodSocket in a chart |
| Blood | The drop, big titles, buttons. It marks one thing per picture: ours, or the one that matters |
| Fresh | Small red text on Night, where Blood is too dark to read. On white, use `#c4162f` |

## Letters

- [Anton](https://fonts.google.com/specimen/Anton), always in capitals, for titles and big numbers.
- [IBM Plex Mono](https://fonts.google.com/specimen/IBM+Plex+Mono) for everything else.

Both are free, under the SIL Open Font License.

## Pictures

- **Pixels**, for the website and the banner: few reds, drawn in dots, with large squares.
- **Film**, for the [trailer](../trailer/README.md): thick glossy blood, black room, one light.

The blood is paint. No wounds, no needles, no bodies.

## Words

Short sentences that anyone understands. The number comes first, then what was measured.

| Yes | No |
|---|---|
| One message. 100,000 people. 0.35 seconds. | Blazing-fast, next-generation messaging |
| 100,000 people in 865 MiB | Ultra-lightweight and infinitely scalable |
| It runs on one machine. There is no clustering. | Not a word about what is missing |

- **The line:** Real time for your app.
- Every number has its test in [`benchmarks/`](../benchmarks/README.md). If it was not measured, it does not go in.
- Other projects are named with respect, next to the setup they were tested in.
- Laravel is one way to use BloodSocket, not the only one.

## Use it

Use the logo to write or talk about BloodSocket. Please do not make it the logo of something else, or use it to suggest that BloodSocket endorses you.

`python3 brand/make.py` draws the SVG files again, for example when a benchmark changes. The banner and the shared picture are frames of the opening scene of the [website](../website/README.md).
