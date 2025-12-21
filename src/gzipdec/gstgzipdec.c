#ifndef PACKAGE
#define PACKAGE "gzipdec"
#endif

#include <gst/gst.h>
#include <zlib.h>

/* Element instance structure */
typedef struct _GstGzipDec {
    GstElement parent;

    GstPad *sinkpad;
    GstPad *srcpad;

    /* zlib decompression state */
    z_stream zstream;
    gboolean initialized;
} GstGzipDec;

typedef struct _GstGzipDecClass {
    GstElementClass parent_class;
} GstGzipDecClass;

G_DEFINE_TYPE(GstGzipDec, gst_gzip_dec, GST_TYPE_ELEMENT)

/* Static pad templates: one sink and one source, always present */
static GstStaticPadTemplate sink_template =
GST_STATIC_PAD_TEMPLATE(
    "sink",
    GST_PAD_SINK,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS("application/x-gzip")
);

static GstStaticPadTemplate src_template =
GST_STATIC_PAD_TEMPLATE(
    "src",
    GST_PAD_SRC,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS("application/octet-stream")
);

/* Decompresses input data incrementally using the zlib streaming API.
 * A single input buffer may produce multiple output buffers. */
static GstFlowReturn
gst_gzip_dec_process_input(GstGzipDec *self, GstMapInfo *in_map)
{
    GstFlowReturn flow = GST_FLOW_OK;

    self->zstream.next_in  = in_map->data;
    self->zstream.avail_in = in_map->size;

    while (self->zstream.avail_in > 0) {

        GstBuffer *outbuf;
        GstMapInfo out_map;
        int ret;

        outbuf = gst_buffer_new_allocate(NULL, 32 * 1024, NULL);
        if (!outbuf)
            return GST_FLOW_ERROR;

        if (!gst_buffer_map(outbuf, &out_map, GST_MAP_WRITE)) {
            gst_buffer_unref(outbuf);
            return GST_FLOW_ERROR;
        }

        self->zstream.next_out  = out_map.data;
        self->zstream.avail_out = out_map.size;

        /* Perform streaming decompression */
        ret = inflate(&self->zstream, Z_NO_FLUSH);

        if (ret != Z_OK && ret != Z_STREAM_END) {
            GST_ELEMENT_ERROR(
                self,
                STREAM,
                DECODE,
                ("Invalid gzip stream"),
                ("zlib error %d", ret)
            );
            gst_buffer_unmap(outbuf, &out_map);
            gst_buffer_unref(outbuf);
            return GST_FLOW_ERROR;
        }

        gsize produced = out_map.size - self->zstream.avail_out;
        gst_buffer_unmap(outbuf, &out_map);

        if (produced > 0) {
            gst_buffer_set_size(outbuf, produced);
            flow = gst_pad_push(self->srcpad, outbuf);
            if (flow != GST_FLOW_OK)
                return flow;
        } else {
            gst_buffer_unref(outbuf);
        }

        if (ret == Z_STREAM_END)
            break;
    }

    return flow;
}

/* Chain function: maps the incoming buffer and feeds it to the
 * streaming gzip decompressor */
static GstFlowReturn
gst_gzip_dec_chain(GstPad *pad,
                   GstObject *parent,
                   GstBuffer *buffer)
{
    (void) pad;  /* Unused */
    GstGzipDec *self = (GstGzipDec *) parent;
    GstMapInfo in_map;
    GstFlowReturn flow;

    if (!gst_buffer_map(buffer, &in_map, GST_MAP_READ))
        return GST_FLOW_ERROR;

    flow = gst_gzip_dec_process_input(self, &in_map);

    gst_buffer_unmap(buffer, &in_map);
    gst_buffer_unref(buffer);

    return flow;
}

/* Handle control events.
 * FLUSH_STOP resets the decompression state to allow decoding a new stream. */
static gboolean
gst_gzip_dec_sink_event(GstPad *pad,
                        GstObject *parent,
                        GstEvent *event)
{
    GstGzipDec *self = (GstGzipDec *) parent;

    switch (GST_EVENT_TYPE(event)) {
    case GST_EVENT_FLUSH_STOP:
        if (self->initialized)
            inflateReset(&self->zstream);
        return gst_pad_push_event(self->srcpad, event);

    case GST_EVENT_EOS:
        return gst_pad_push_event(self->srcpad, event);

    default:
        return gst_pad_event_default(pad, parent, event);
    }
}

/* Initialize the gzip decompression context.
 * inflateInit2() with 16 + MAX_WBITS enables gzip header handling. */
static gboolean
gst_gzip_dec_start(GstGzipDec *self)
{
    self->zstream.zalloc = Z_NULL;
    self->zstream.zfree  = Z_NULL;
    self->zstream.opaque = Z_NULL;

    if (inflateInit2(&self->zstream, 16 + MAX_WBITS) != Z_OK)
        return FALSE;

    self->initialized = TRUE;
    return TRUE;
}

/* Release decompression resources */
static void
gst_gzip_dec_stop(GstGzipDec *self)
{
    if (self->initialized) {
        inflateEnd(&self->zstream);
        self->initialized = FALSE;
    }
}

/* Tie start/stop to the element state machine */
static GstStateChangeReturn
gst_gzip_dec_change_state(GstElement *element,
                          GstStateChange transition)
{
    GstGzipDec *self = (GstGzipDec *) element;
    GstStateChangeReturn ret;

    switch (transition) {
    case GST_STATE_CHANGE_NULL_TO_READY:
        if (!gst_gzip_dec_start(self))
            return GST_STATE_CHANGE_FAILURE;
        break;
    default:
        break;
    }

    ret = GST_ELEMENT_CLASS(gst_gzip_dec_parent_class)
              ->change_state(element, transition);

    if (ret == GST_STATE_CHANGE_FAILURE)
        return ret;

    switch (transition) {
    case GST_STATE_CHANGE_READY_TO_NULL:
        gst_gzip_dec_stop(self);
        break;
    default:
        break;
    }

    return ret;
}

static void
gst_gzip_dec_class_init(GstGzipDecClass *klass)
{
    GstElementClass *element_class = GST_ELEMENT_CLASS(klass);

    element_class->change_state = gst_gzip_dec_change_state;

    gst_element_class_set_static_metadata(
        element_class,
        "Gzip decoder",
        "Codec/Decoder",
        "Decompresses gzip-compressed streams",
        "Xian Priego <xianpriego@gmail.com>"
    );

    gst_element_class_add_pad_template(
        element_class,
        gst_static_pad_template_get(&sink_template)
    );
    gst_element_class_add_pad_template(
        element_class,
        gst_static_pad_template_get(&src_template)
    );
}

static void
gst_gzip_dec_init(GstGzipDec *self)
{
    self->sinkpad =
        gst_pad_new_from_static_template(&sink_template, "sink");
    self->srcpad =
        gst_pad_new_from_static_template(&src_template, "src");

    gst_pad_set_chain_function(self->sinkpad, gst_gzip_dec_chain);
    gst_pad_set_event_function(self->sinkpad, gst_gzip_dec_sink_event);

    gst_element_add_pad(GST_ELEMENT(self), self->sinkpad);
    gst_element_add_pad(GST_ELEMENT(self), self->srcpad);
}

/* Plugin entry point */
static gboolean
plugin_init(GstPlugin *plugin)
{
    return gst_element_register(
        plugin,
        "gzipdec",
        GST_RANK_NONE,
        gst_gzip_dec_get_type()
    );
}

GST_PLUGIN_DEFINE(
    GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    gzipdec,
    "Gzip decoder plugin",
    plugin_init,
    "0.1.0",
    "LGPL",
    PACKAGE,
    "https://example.com"
)
