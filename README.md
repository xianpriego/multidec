
---

# zstddec – GStreamer Zstandard decoder

This repository contains a simple GStreamer decoder plugin for Zstandard-compressed streams.

The plugin accepts a Zstandard-compressed byte stream on its sink pad and outputs the corresponding decompressed byte stream on its source pad. It is implemented using the libzstd streaming API and is designed to work with arbitrary input buffer sizes.

## Design notes

* The plugin is implemented as a custom `GstElement`, using a chain-based processing model. Incoming buffers are handled through the sink pad chain function, while control events (such as EOS and flushes) are handled through a dedicated event function.
* Decompression is performed using the libzstd streaming API (`ZSTD_DStream`), which allows processing compressed data incrementally as it arrives, without requiring full frames or fixed-size input buffers.
* The decompression context is created once and reused for the lifetime of the element. It is reset when required (for example on flush events) to ensure correct stream handling.
* The plugin does not implement an explicit GStreamer state machine, as it does not manage complex resources or external state. Initialization, reset and cleanup of internal state are handled directly where needed.

## Pads and caps

* Sink pad: `application/x-zstd`
* Source pad: `application/octet-stream`

Both pads are defined as static and with `GST_PAD_ALWAYS` availability, since the element always exposes exactly one sink pad and one source pad and does not require dynamic pad creation.

The element does not attempt to interpret the decompressed data and outputs raw bytes.

## Building

```sh
meson setup build
ninja -C build
export GST_PLUGIN_PATH=$PWD/build/src
```

## Usage

Example pipeline:

```sh
gst-launch-1.0 filesrc location=file.txt.zst ! zstddec ! filesink location=file.txt
```

The output file should be identical to:

```sh
zstd -d file.txt.zst > file.txt
```

---

