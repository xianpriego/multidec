#ifndef PACKAGE
#define PACKAGE "multidec"
#endif

#include <gst/gst.h>

typedef enum {
    MULTIDEC_STATE_DETECTING,
    MULTIDEC_STATE_ZSTD,
    MULTIDEC_STATE_GZIP,
    MULTIDEC_STATE_BZIP2
} GstMultiDecState;

typedef struct _GstMultiDec {
    GstBin parent;

    GstPad *sinkpad;
    GstPad *srcpad;              

    GstElement *decoder;         
    GstMultiDecState state;

    GByteArray *header;          

    GstEvent *stream_start;      
    GstEvent *segment;
} GstMultiDec;

typedef struct _GstMultiDecClass {
    GstBinClass parent_class;
} GstMultiDecClass;

G_DEFINE_TYPE(GstMultiDec, gst_multi_dec, GST_TYPE_BIN)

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

    gst_bin_add(GST_BIN(self), self->decoder);
    gst_element_sync_state_with_parent(self->decoder);

    GstPad *dec_src = gst_element_get_static_pad(self->decoder, "src");
    gst_ghost_pad_set_target(GST_GHOST_PAD(self->srcpad), dec_src);
    gst_object_unref(dec_src);

    return TRUE;
}


static GstFlowReturn
gst_multidec_chain(GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
    GstMultiDec *self = (GstMultiDec *) parent;
    GstMapInfo map;

    if (!gst_buffer_map(buffer, &map, GST_MAP_READ))
        return GST_FLOW_ERROR;

    if (self->state == MULTIDEC_STATE_DETECTING) {

        g_byte_array_append(self->header, map.data, map.size);

        self->state = gst_multidec_detect(
            self->header->data, self->header->len
        );

        if (self->state == MULTIDEC_STATE_DETECTING) {
            gst_buffer_unmap(buffer, &map);
            gst_buffer_unref(buffer);
            return GST_FLOW_OK;
        }

        if (!gst_multidec_create_decoder(self)) {
            gst_buffer_unmap(buffer, &map);
            gst_buffer_unref(buffer);
            return GST_FLOW_ERROR;
        }

        GstPad *dec_sink =
            gst_element_get_static_pad(self->decoder, "sink");

        if (self->stream_start)
            gst_pad_send_event(dec_sink,
                               gst_event_ref(self->stream_start));

        if (self->segment)
            gst_pad_send_event(dec_sink,
                               gst_event_ref(self->segment));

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

        gst_pad_chain(dec_sink, header_buf);
        gst_object_unref(dec_sink);

        g_byte_array_free(self->header, TRUE);
        self->header = NULL;
    }

    gst_buffer_unmap(buffer, &map);

    GstPad *dec_sink =
        gst_element_get_static_pad(self->decoder, "sink");

    GstFlowReturn flow = gst_pad_chain(dec_sink, buffer);
    gst_object_unref(dec_sink);

    return flow;
}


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
    self->sinkpad =
        gst_pad_new_from_static_template(&sink_template, "sink");

    gst_pad_set_chain_function(self->sinkpad, gst_multidec_chain);
    gst_pad_set_event_function(self->sinkpad, gst_multidec_sink_event);

    gst_element_add_pad(GST_ELEMENT(self), self->sinkpad);

    self->srcpad =
        gst_ghost_pad_new_no_target("src", GST_PAD_SRC);
    gst_element_add_pad(GST_ELEMENT(self), self->srcpad);

    self->state = MULTIDEC_STATE_DETECTING;
    self->header = g_byte_array_new();
    self->stream_start = NULL;
    self->segment = NULL;
}

/* ------------------------------------------------------------ */
/* Plugin registration                                          */
/* ------------------------------------------------------------ */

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
