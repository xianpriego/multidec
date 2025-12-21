#ifndef PACKAGE
#define PACKAGE "zstddec"
#endif

#include <gst/gst.h>
#include <zstd.h>

/* Element instance structure */
typedef struct _GstZstdDec {
    GstElement parent;

    GstPad *sinkpad;
    GstPad *srcpad;

    /* Streaming decompression context */
    ZSTD_DStream *dstream;
} GstZstdDec;

typedef struct _GstZstdDecClass {
    GstElementClass parent_class;
} GstZstdDecClass;

G_DEFINE_TYPE(GstZstdDec, gst_zstd_dec, GST_TYPE_ELEMENT)

/* Static pad templates: one sink and one source, always present */
static GstStaticPadTemplate sink_template =
GST_STATIC_PAD_TEMPLATE(
    "sink",
    GST_PAD_SINK,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS("application/x-zstd")
);

static GstStaticPadTemplate src_template =
GST_STATIC_PAD_TEMPLATE(
    "src",
    GST_PAD_SRC,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS("application/octet-stream")
);

/* Decompresses input data incrementally using the libzstd streaming API.
 * A single input buffer may produce multiple output buffers. */
static GstFlowReturn
gst_zstd_dec_process_input(GstZstdDec *self, ZSTD_inBuffer *input)
{
    while (input->pos < input->size) {

        GstBuffer *outbuf;
        GstMapInfo out_map;
        ZSTD_outBuffer output;
        size_t ret;

        outbuf = gst_buffer_new_allocate(
            NULL, ZSTD_DStreamOutSize(), NULL);
        if (!outbuf)
            return GST_FLOW_ERROR;

        if (!gst_buffer_map(outbuf, &out_map, GST_MAP_WRITE)) {
            gst_buffer_unref(outbuf);
            return GST_FLOW_ERROR;
        }

        output.dst  = out_map.data;
        output.size = out_map.size;
        output.pos  = 0;

        ret = ZSTD_decompressStream(self->dstream, &output, input);

        if (ZSTD_isError(ret)) {
            GST_ELEMENT_ERROR(
                self,
                STREAM,
                DECODE,
                ("Input is not a valid Zstandard stream"),
                ("%s", ZSTD_getErrorName(ret))
            );
            gst_buffer_unmap(outbuf, &out_map);
            gst_buffer_unref(outbuf);
            return GST_FLOW_ERROR;
        }

        gst_buffer_unmap(outbuf, &out_map);

        if (output.pos > 0) {
            gst_buffer_set_size(outbuf, output.pos);
            GstFlowReturn flow = gst_pad_push(self->srcpad, outbuf);
            if (flow != GST_FLOW_OK)
                return flow;
        } else {
            gst_buffer_unref(outbuf);
        }
    }

    return GST_FLOW_OK;
}

/* Chain function: maps the incoming buffer and feeds it to the streaming
 * decompressor */
static GstFlowReturn
gst_zstd_dec_chain(GstPad *pad,
                   GstObject *parent,
                   GstBuffer *buffer)
{
    GstZstdDec *self = (GstZstdDec *) parent;
    GstMapInfo in_map;
    GstFlowReturn flow;
    ZSTD_inBuffer input;

    (void) pad;

    if (!gst_buffer_map(buffer, &in_map, GST_MAP_READ))
        return GST_FLOW_ERROR;

    input.src  = in_map.data;
    input.size = in_map.size;
    input.pos  = 0;

    flow = gst_zstd_dec_process_input(self, &input);

    gst_buffer_unmap(buffer, &in_map);
    gst_buffer_unref(buffer);

    return flow;
}

/* Handle control events.
 * FLUSH_STOP resets the decompression context to start a new stream cleanly. */
static gboolean
gst_zstd_dec_sink_event(GstPad *pad,
                        GstObject *parent,
                        GstEvent *event)
{
    GstZstdDec *self = (GstZstdDec *) parent;

    (void) pad;

    switch (GST_EVENT_TYPE(event)) {
    case GST_EVENT_EOS:
        return gst_pad_push_event(self->srcpad, event);

    case GST_EVENT_FLUSH_STOP:
        if (self->dstream)
            ZSTD_initDStream(self->dstream);
        return gst_pad_push_event(self->srcpad, event);

    default:
        return gst_pad_event_default(pad, parent, event);
    }
}

/* Initialize the streaming decompression context */
static gboolean
gst_zstd_dec_start(GstZstdDec *self)
{
    self->dstream = ZSTD_createDStream();
    if (!self->dstream)
        return FALSE;

    if (ZSTD_isError(ZSTD_initDStream(self->dstream))) {
        ZSTD_freeDStream(self->dstream);
        self->dstream = NULL;
        return FALSE;
    }

    return TRUE;
}

/* Release decompression resources */
static void
gst_zstd_dec_stop(GstZstdDec *self)
{
    if (self->dstream) {
        ZSTD_freeDStream(self->dstream);
        self->dstream = NULL;
    }
}

/* State change handler: ties start/stop to the element lifecycle */
static GstStateChangeReturn
gst_zstd_dec_change_state(GstElement *element, GstStateChange transition)
{
    GstZstdDec *self = (GstZstdDec *) element;
    GstStateChangeReturn ret;

    switch (transition) {
    case GST_STATE_CHANGE_NULL_TO_READY:
        if (!gst_zstd_dec_start(self))
            return GST_STATE_CHANGE_FAILURE;
        break;
    default:
        break;
    }

    ret = GST_ELEMENT_CLASS(gst_zstd_dec_parent_class)
              ->change_state(element, transition);

    if (ret == GST_STATE_CHANGE_FAILURE)
        return ret;

    switch (transition) {
    case GST_STATE_CHANGE_READY_TO_NULL:
        gst_zstd_dec_stop(self);
        break;
    default:
        break;
    }

    return ret;
}

static void
gst_zstd_dec_class_init(GstZstdDecClass *klass)
{
    GstElementClass *element_class = GST_ELEMENT_CLASS(klass);

    element_class->change_state = gst_zstd_dec_change_state;

    gst_element_class_set_static_metadata(
        element_class,
        "Zstd decoder",
        "Codec/Decoder",
        "Decompresses Zstandard-compressed streams",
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
gst_zstd_dec_init(GstZstdDec *self)
{
    self->sinkpad =
        gst_pad_new_from_static_template(&sink_template, "sink");
    self->srcpad =
        gst_pad_new_from_static_template(&src_template, "src");

    gst_pad_set_chain_function(self->sinkpad, gst_zstd_dec_chain);
    gst_pad_set_event_function(self->sinkpad, gst_zstd_dec_sink_event);

    gst_element_add_pad(GST_ELEMENT(self), self->sinkpad);
    gst_element_add_pad(GST_ELEMENT(self), self->srcpad);
}

/* Plugin entry point */
static gboolean
plugin_init(GstPlugin *plugin)
{
    return gst_element_register(
        plugin,
        "zstddec",
        GST_RANK_NONE,
        gst_zstd_dec_get_type()
    );
}

GST_PLUGIN_DEFINE(
    GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    zstddec,
    "Zstandard decoder plugin",
    plugin_init,
    "0.1.0",
    "LGPL",
    PACKAGE,
    "https://example.com"
)
