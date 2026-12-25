# D600 sidecar

Receives raw scans from the ESP32 (chunked POST, `X-D600-*` headers),
decodes simplex/duplex, auto-fits the document (deskew, crop to paper,
levels), builds a PDF and drops it atomically into the Paperless
consume directory. No OCR — Paperless does that on the PDF.

## Deploy (Portainer)

Build context is the repository root (the sidecar uses
`driver/d600_image.py`):

```sh
docker build -f sidecar/Dockerfile -t d600-sidecar .
```

Then in Portainer: Stacks → Add stack → paste `docker-compose.yml`,
replace the `build:` block with `image: d600-sidecar:latest` if you
built the image yourself, set the consume volume path and
`D600_AUTH_TOKEN`, deploy.

## Scanner config

- Upload URL: `http://<docker-host>:8080/upload`
- Auth header: `Authorization`, token: same value as `D600_AUTH_TOKEN`
  (including the `Bearer ` prefix if you keep it).
- The firmware health-probes the upload URL with GET; `/`, `/upload`
  and `/health` answer 200 without auth.

## Environment

| Variable | Default | Meaning |
|---|---|---|
| `D600_AUTH_HEADER` | `Authorization` | Header the scanner sends |
| `D600_AUTH_TOKEN` | _(empty = no auth)_ | Expected header value |
| `D600_CONSUME_DIR` | `/consume` | Paperless consume directory |
| `D600_DATA_DIR` | `/data` | Raw scans, job state, debug |
| `D600_DEFAULT_PROFILE` | `auto` | `auto` \| `docG` \| `docC` \| `photo` |
| `D600_RAW_TTL_DAYS` | `14` | Keep raw `.bin` N days; `0` deletes after PDF |
| `D600_DEBUG` | `false` | Save pipeline stage PNGs under `/data/debug` |
| `D600_PORT` | `8080` | Listen port |

## Reliability

Raw scan + metadata are written to `/data/raw` before processing.
On startup, any raw job without a PDF in consume is re-queued, so a
restart or crash mid-processing loses nothing. The PDF is written to
a hidden temp file inside consume and `os.replace`d into place, so
Paperless never sees a partial file.

## Tests

```sh
pip install -r sidecar/requirements-dev.txt
python -m pytest sidecar/tests -q
```

## Why Python, not Go

A Go binary would be ~15 MB, but the image pipeline needs OpenCV-grade
geometry (min-area-rect deskew, morphology, LAB levels). In Go that means
gocv + system OpenCV libraries, which lands at the same or larger image
than this one (~350 MB: python slim + opencv-python-headless + numpy)
with cgo fragility on top. Pure-Go imaging has no equivalent deskew/crop
quality. So Python stays; the size cost is OpenCV, not the language.

Deskew/crop approach: paper-edge detection against the black transport
(contour + min-area rect, text-line morphology fallback), crop to paper,
profile-based levels (`docG`/`docC` whiten paper, `photo` is near-identity
so ID/bank card colors survive). unpaper-style cleanup was considered and
rejected for now: it targets binarized book scans and would fight the
color profiles; the contour approach matches commercial sheetfed behavior
on this hardware because the transport background is uniformly black.
