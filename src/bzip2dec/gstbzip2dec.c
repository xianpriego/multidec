#ifndef PACKAGE
#define PACKAGE "bzip2dec"
#endif

#include <gst/gst.h>
#include <bzlib.h>

/* Element instance structure */
typedef struct _GstBzip2Dec {
    GstElement parent;

    GstPad *sinkpad;
    GstPad *srcpad;

    /* bzip2 decompression state */
    bz_stream bzstream;
    gboolean initialized;
} GstBzip2Dec;

typedef struct _GstBzip2DecClass {
    GstElementClass parent_class;
} GstBzip2DecClass;

G_DEFINE_TYPE(GstBzip2Dec, gst_bzip2_dec, GST_TYPE_ELEMENT)

/* Static pad templates: one sink and one source, always present */
static GstStaticPadTemplate sink_template =
GST_STATIC_PAD_TEMPLATE(
    "sink",
    GST_PAD_SINK,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS("application/x-bzip2")
);

static GstStaticPadTemplate src_template =
GST_STATIC_PAD_TEMPLATE(
    "src",
    GST_PAD_SRC,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS("application/octet-stream")
);

/* Decompresses input data incrementally using the bzip2 streaming API.
 * A single input buffer may generate multiple output buffers. */
static GstFlowReturn
gst_bzip2_dec_process_input(GstBzip2Dec *self, GstMapInfo *in_map)
{
    GstFlowReturn flow = GST_FLOW_OK;

    self->bzstream.next_in  = (char *) in_map->data;
    self->bzstream.avail_in = in_map->size;

    while (self->bzstream.avail_in > 0) {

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

        self->bzstream.next_out  = (char *) out_map.data;
        self->bzstream.avail_out = out_map.size;

        ret = BZ2_bzDecompress(&self->bzstream);

        if (ret != BZ_OK && ret != BZ_STREAM_END) {
            GST_ELEMENT_ERROR(
                self,
                STREAM,
                DECODE,
                ("Invalid bzip2 stream"),
                ("bzip2 error %d", ret)
            );
            gst_buffer_unmap(outbuf, &out_map);
            gst_buffer_unref(outbuf);
            return GST_FLOW_ERROR;
        }

        gsize produced = out_map.size - self->bzstream.avail_out;
        gst_buffer_unmap(outbuf, &out_map);

        if (produced > 0) {
            gst_buffer_set_size(outbuf, produced);
            flow = gst_pad_push(self->srcpad, outbuf);
            if (flow != GST_FLOW_OK)
                return flow;
        } else {
            gst_buffer_unref(outbuf);
        }

        if (ret == BZ_STREAM_END)
            break;
    }

    return flow;
}

/* Chain function: maps the incoming buffer and feeds it to the
 * streaming bzip2 decompressor */
static GstFlowReturn
gst_bzip2_dec_chain(GstPad *pad,
                    GstObject *parent,
                    GstBuffer *buffer)
{
    (void) pad;  /* Unused */
    GstBzip2Dec *self = (GstBzip2Dec *) parent;
    GstMapInfo in_map;
    GstFlowReturn flow;

    if (!gst_buffer_map(buffer, &in_map, GST_MAP_READ))
        return GST_FLOW_ERROR;

    flow = gst_bzip2_dec_process_input(self, &in_map);

    gst_buffer_unmap(buffer, &in_map);
    gst_buffer_unref(buffer);

    return flow;
}

/* Handle control events.
 * FLUSH_STOP resets the decompression state to start a new stream cleanly. */
static gboolean
gst_bzip2_dec_sink_event(GstPad *pad,
                         GstObject *parent,
                         GstEvent *event)
{
    GstBzip2Dec *self = (GstBzip2Dec *) parent;

    switch (GST_EVENT_TYPE(event)) {
    case GST_EVENT_FLUSH_STOP:
        if (self->initialized) {
            BZ2_bzDecompressEnd(&self->bzstream);
            BZ2_bzDecompressInit(&self->bzstream, 0, 0);
        }
        return gst_pad_push_event(self->srcpad, event);

    case GST_EVENT_EOS:
        return gst_pad_push_event(self->srcpad, event);

    default:
        return gst_pad_event_default(pad, parent, event);
    }
}

/* Initialize the bzip2 decompression context */
static gboolean
gst_bzip2_dec_start(GstBzip2Dec *self)
{
    self->bzstream.bzalloc = NULL;
    self->bzstream.bzfree  = NULL;
    self->bzstream.opaque  = NULL;

    if (BZ2_bzDecompressInit(&self->bzstream, 0, 0) != BZ_OK)
        return FALSE;

    self->initialized = TRUE;
    return TRUE;
}

/* Release decompression resources */
static void
gst_bzip2_dec_stop(GstBzip2Dec *self)
{
    if (self->initialized) {
        BZ2_bzDecompressEnd(&self->bzstream);
        self->initialized = FALSE;
    }
}

/* Tie start/stop to the element state machine */
static GstStateChangeReturn
gst_bzip2_dec_change_state(GstElement *element,
                           GstStateChange transition)
{
    GstBzip2Dec *self = (GstBzip2Dec *) element;
    GstStateChangeReturn ret;

    switch (transition) {
    case GST_STATE_CHANGE_NULL_TO_READY:
        if (!gst_bzip2_dec_start(self))
            return GST_STATE_CHANGE_FAILURE;
        break;
    default:
        break;
    }

    ret = GST_ELEMENT_CLASS(gst_bzip2_dec_parent_class)
              ->change_state(element, transition);

    if (ret == GST_STATE_CHANGE_FAILURE)
        return ret;

    switch (transition) {
    case GST_STATE_CHANGE_READY_TO_NULL:
        gst_bzip2_dec_stop(self);
        break;
    default:
        break;
    }

    return ret;
}

static void
gst_bzip2_dec_class_init(GstBzip2DecClass *klass)
{
    GstElementClass *element_class = GST_ELEMENT_CLASS(klass);

    element_class->change_state = gst_bzip2_dec_change_state;

    gst_element_class_set_static_metadata(
        element_class,
        "Bzip2 decoder",
        "Codec/Decoder",
        "Decompresses bzip2-compressed streams",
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
gst_bzip2_dec_init(GstBzip2Dec *self)
{
    self->sinkpad =
        gst_pad_new_from_static_template(&sink_template, "sink");
    self->srcpad =
        gst_pad_new_from_static_template(&src_template, "src");

    gst_pad_set_chain_function(self->sinkpad, gst_bzip2_dec_chain);
    gst_pad_set_event_function(self->sinkpad, gst_bzip2_dec_sink_event);

    gst_element_add_pad(GST_ELEMENT(self), self->sinkpad);
    gst_element_add_pad(GST_ELEMENT(self), self->srcpad);
}

/* Plugin entry point */
static gboolean
plugin_init(GstPlugin *plugin)
{
    return gst_element_register(
        plugin,
        "bzip2dec",
        GST_RANK_NONE,
        gst_bzip2_dec_get_type()
    );
}

GST_PLUGIN_DEFINE(
    GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    bzip2dec,
    "Bzip2 decoder plugin",
    plugin_init,
    "0.1.0",
    "LGPL",
    PACKAGE,
    "https://example.com"
)
