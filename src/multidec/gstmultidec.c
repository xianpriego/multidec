#ifndef PACKAGE
#define PACKAGE "multidec"
#endif

#include <gst/gst.h>

/* Enumeration used to track which compression format has been detected */
typedef enum {
    MULTIDEC_STATE_DETECTING,
    MULTIDEC_STATE_ZSTD,
    MULTIDEC_STATE_GZIP,
    MULTIDEC_STATE_BZIP2
} GstMultiDecState;

/* multidec is implemented as a GstBin. It owns a real sink pad, and a ghost
 * source pad which will later proxy the selected internal decoder src pad. */
typedef struct _GstMultiDec {
    GstBin parent;

    GstPad *sinkpad;              /* Real sink pad, used to inspect incoming data */
    GstPad *srcpad;               /* Ghost src pad, target set after detection */

    GstElement *decoder;          /* Selected internal decoder element */
    GstMultiDecState state;

    GByteArray *header;           /* Buffered data used for format detection */

    /* Cached events received before the decoder exists. These are replayed
     * once the internal decoder is created to avoid data-before-event warnings. */
    GstEvent *stream_start;
    GstEvent *segment;
} GstMultiDec;

typedef struct _GstMultiDecClass {
    GstBinClass parent_class;
} GstMultiDecClass;

G_DEFINE_TYPE(GstMultiDec, gst_multi_dec, GST_TYPE_BIN)

/* Static pad templates: the bin always exposes exactly one sink and one src pad */
static GstStaticPadTemplate sink_template =
GST_STATIC_PAD_TEMPLATE(
    "sink",
    GST_PAD_SINK,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS_ANY
);

static GstStaticPadTemplate src_template =
GST_STATIC_PAD_TEMPLATE(
    "src",
    GST_PAD_SRC,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS_ANY
);

/* Inspect the first bytes of the stream to identify the compression format */
static GstMultiDecState
gst_multidec_detect(const guint8 *data, gsize size)
{
    if (size >= 4 &&
        data[0] == 0x28 && data[1] == 0xB5 &&
        data[2] == 0x2F && data[3] == 0xFD)
        return MULTIDEC_STATE_ZSTD;

    if (size >= 2 &&
        data[0] == 0x1F && data[1] == 0x8B)
        return MULTIDEC_STATE_GZIP;

    if (size >= 3 &&
        data[0] == 'B' && data[1] == 'Z' && data[2] == 'h')
        return MULTIDEC_STATE_BZIP2;

    return MULTIDEC_STATE_DETECTING;
}

/* Create and attach the appropriate internal decoder based on the detected format */
static gboolean
gst_multidec_create_decoder(GstMultiDec *self)
{
    const gchar *factory = NULL;

    switch (self->state) {
    case MULTIDEC_STATE_ZSTD:
        factory = "zstddec";
        break;
    case MULTIDEC_STATE_GZIP:
        factory = "gzipdec";
        break;
    case MULTIDEC_STATE_BZIP2:
        factory = "bzip2dec";
        break;
    default:
        return FALSE;
    }

    self->decoder = gst_element_factory_make(factory, NULL);
    if (!self->decoder)
        return FALSE;

    /* Add decoder to the bin and bring it to the same state as the bin */
    gst_bin_add(GST_BIN(self), self->decoder);
    gst_element_sync_state_with_parent(self->decoder);

    /* Expose the decoder src pad through the bin src ghost pad */
    GstPad *dec_src = gst_element_get_static_pad(self->decoder, "src");
    gst_ghost_pad_set_target(GST_GHOST_PAD(self->srcpad), dec_src);
    gst_object_unref(dec_src);

    return TRUE;
}

/* Chain function:
 *
 * While the compression format is unknown, incoming buffers are accumulated
 * for format detection. Once the format is detected, the appropriate internal
 * decoder is created and all previously buffered data is replayed to it.
 *
 * The buffer that triggers detection is included in the replayed data and
 * must not be forwarded again to avoid duplication.
 */
static GstFlowReturn
gst_multidec_chain(GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
    GstMultiDec *self = (GstMultiDec *) parent;
    GstMapInfo map;
    gboolean buffer_consumed = FALSE;
    GstFlowReturn flow = GST_FLOW_OK;

    if (!gst_buffer_map(buffer, &map, GST_MAP_READ))
        return GST_FLOW_ERROR;

    if (self->state == MULTIDEC_STATE_DETECTING) {

        /* Accumulate data for format detection */
        g_byte_array_append(self->header, map.data, map.size);

        self->state = gst_multidec_detect(
            self->header->data, self->header->len
        );

        /* Not enough data yet: consume buffer and wait */
        if (self->state == MULTIDEC_STATE_DETECTING) {
            gst_buffer_unmap(buffer, &map);
            gst_buffer_unref(buffer);
            return GST_FLOW_OK;
        }

        /* Format detected: create the internal decoder */
        if (!gst_multidec_create_decoder(self)) {
            gst_buffer_unmap(buffer, &map);
            gst_buffer_unref(buffer);
            return GST_FLOW_ERROR;
        }

        GstPad *dec_sink =
            gst_element_get_static_pad(self->decoder, "sink");

        /* Replay cached STREAM_START and SEGMENT events */
        if (self->stream_start)
            gst_pad_send_event(dec_sink,
                               gst_event_ref(self->stream_start));

        if (self->segment)
            gst_pad_send_event(dec_sink,
                               gst_event_ref(self->segment));

        /* Replay all buffered data (including the current buffer) */
        GstBuffer *header_buf =
            gst_buffer_new_wrapped_full(
                GST_MEMORY_FLAG_READONLY,
                self->header->data,
                self->header->len,
                0,
                self->header->len,
                NULL,
                NULL
            );

        flow = gst_pad_chain(dec_sink, header_buf);
        gst_object_unref(dec_sink);

        g_byte_array_free(self->header, TRUE);
        self->header = NULL;

        /* The current buffer has already been forwarded as part of header_buf */
        buffer_consumed = TRUE;
    }

    gst_buffer_unmap(buffer, &map);

    /* Forward the buffer only if it has not already been consumed */
    if (!buffer_consumed) {
        GstPad *dec_sink =
            gst_element_get_static_pad(self->decoder, "sink");

        flow = gst_pad_chain(dec_sink, buffer);
        gst_object_unref(dec_sink);
    } else {
        gst_buffer_unref(buffer);
    }

    return flow;
}


/* Sink pad event handler: cache events that may arrive before the decoder exists */
static gboolean
gst_multidec_sink_event(GstPad *pad, GstObject *parent, GstEvent *event)
{
    GstMultiDec *self = (GstMultiDec *) parent;

    switch (GST_EVENT_TYPE(event)) {

    case GST_EVENT_STREAM_START:
        gst_clear_event(&self->stream_start);
        self->stream_start = gst_event_ref(event);
        return TRUE;

    case GST_EVENT_SEGMENT:
        gst_clear_event(&self->segment);
        self->segment = gst_event_ref(event);
        return TRUE;

    case GST_EVENT_FLUSH_STOP:
        /* Reset detection state and cached events on flush */
        self->state = MULTIDEC_STATE_DETECTING;
        self->decoder = NULL;

        gst_clear_event(&self->stream_start);
        gst_clear_event(&self->segment);

        if (self->header)
            g_byte_array_free(self->header, TRUE);
        self->header = g_byte_array_new();

        return gst_pad_event_default(pad, parent, event);

    default:
        return gst_pad_event_default(pad, parent, event);
    }
}

static void
gst_multi_dec_class_init(GstMultiDecClass *klass)
{
    GstElementClass *element_class = GST_ELEMENT_CLASS(klass);

    gst_element_class_set_static_metadata(
        element_class,
        "Multi-format decoder",
        "Codec/Decoder",
        "Autodetects and decodes zstd, gzip and bzip2 streams",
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
gst_multi_dec_init(GstMultiDec *self)
{
    /* Create a real sink pad to intercept data and events */
    self->sinkpad =
        gst_pad_new_from_static_template(&sink_template, "sink");

    gst_pad_set_chain_function(self->sinkpad, gst_multidec_chain);
    gst_pad_set_event_function(self->sinkpad, gst_multidec_sink_event);

    gst_element_add_pad(GST_ELEMENT(self), self->sinkpad);

    /* Create a ghost src pad without target; the target is set after detection */
    self->srcpad =
        gst_ghost_pad_new_no_target("src", GST_PAD_SRC);
    gst_element_add_pad(GST_ELEMENT(self), self->srcpad);

    self->state = MULTIDEC_STATE_DETECTING;
    self->header = g_byte_array_new();
    self->stream_start = NULL;
    self->segment = NULL;
}

/* Plugin registration */

static gboolean
plugin_init(GstPlugin *plugin)
{
    return gst_element_register(
        plugin,
        "multidec",
        GST_RANK_NONE,
        gst_multi_dec_get_type()
    );
}

GST_PLUGIN_DEFINE(
    GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    multidec,
    "Multi-format decoder",
    plugin_init,
    "0.1.0",
    "LGPL",
    PACKAGE,
    "https://example.com"
)
