cc = meson.get_compiler('c')

bzip2_dep = cc.find_library('bz2', required: true)

shared_library(
  'gstbzip2dec',
  'gstbzip2dec.c',
  dependencies: [
    gst_dep,
    gst_base_dep,
    bzip2_dep,
  ],
  install: true,
  install_dir: gstreamer_plugindir
)
