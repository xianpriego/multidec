# multidec – GStreamer multi-format decompression plugin

This repository contains a set of GStreamer decoder plugins for streaming decompression, together with a multi-format decoder element that automatically detects the compression format at runtime.

The project provides individual decoders for Zstandard, gzip and bzip2, as well as a `multidec` element that inspects the incoming byte stream and transparently delegates decoding to the appropriate internal decoder.

## Overview

The following elements are implemented:

* `zstddec`: Decoder for Zstandard-compressed streams
* `gzipdec`: Decoder for gzip-compressed streams
* `bzip2dec`: Decoder for bzip2-compressed streams
* `multidec`: Multi-format decoder with automatic compression detection

## Design notes

* The decoders are implemented as custom `GstElement` instances using a chain-based processing model.
* Decompression is performed using the streaming APIs provided by the respective libraries (`libzstd`, `zlib`, `libbz2`), allowing compressed data to be processed incrementally as buffers arrive.
* The `multidec` element is implemented as a `GstBin` with static pads and a ghost source pad. It buffers the initial input data until the compression format can be identified, then creates and connects the appropriate internal decoder.
* Internal resources are initialized, reset or released as required, relying on GStreamer’s normal element lifecycle and event handling.

## Pads and caps

All decoder elements expose:

* Sink pad: compressed byte stream
* Source pad: `application/octet-stream`

The pads are defined as static and with `GST_PAD_ALWAYS` availability, since each element always exposes exactly one sink pad and one source pad and does not require dynamic pad creation.

## Building

```sh
meson setup build
ninja -C build
export GST_PLUGIN_PATH=$PWD/build/src
```

## Usage

Using a specific decoder:

```sh
gst-launch-1.0 filesrc location=file.txt.zst ! zstddec ! filesink location=file.txt
```

Using the multi-format decoder with automatic detection:

```sh
gst-launch-1.0 filesrc location=file.txt.zst ! multidec ! filesink location=file.txt
```

The output file should be identical to decompressing the input file using the corresponding command-line tool (for example `zstd -d`, `gzip -d`, or `bzip2 -d`).

## License

This project is licensed under the GNU Lesser General Public License (LGPL), version 2.1 or later.
