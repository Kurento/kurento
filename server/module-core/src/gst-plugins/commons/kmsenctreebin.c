/*
 * (C) Copyright 2014 Kurento (http://kurento.org/)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 */

#ifdef HAVE_CONFIG_H
#  include <config.h>
#endif

#include "kmsenctreebin.h"
#include "kmsutils.h"

#define GST_DEFAULT_NAME "enctreebin"
#define GST_CAT_DEFAULT kms_enc_tree_bin_debug
GST_DEBUG_CATEGORY_STATIC (GST_CAT_DEFAULT);

#define LEAKY_TIME 600000000    /*600 ms */
#define kms_enc_tree_bin_parent_class parent_class
G_DEFINE_TYPE (KmsEncTreeBin, kms_enc_tree_bin, KMS_TYPE_TREE_BIN);

#define KMS_ENC_TREE_BIN_GET_PRIVATE(obj) ( \
  G_TYPE_INSTANCE_GET_PRIVATE (             \
    (obj),                                  \
    KMS_TYPE_ENC_TREE_BIN,                  \
    KmsEncTreeBinPrivate                    \
  )                                         \
)

#define KMS_ENC_TREE_BIN_LIMIT(obj, value) \
  MAX((obj)->priv->min_bitrate,MIN((obj)->priv->max_bitrate, (value)))

typedef enum
{
  X265,
  AV1,
  VP9,
  VP8,
  X264,
  OPENH264,
  OPUS,
  UNSUPPORTED
} EncoderType;

struct _KmsEncTreeBinPrivate
{
  GstElement *enc;
  GstElement *parser;           /* Only used by encoders that need one (x265) */
  EncoderType enc_type;
  RembEventManager *remb_manager;

  gint remb_bitrate;
  gint tag_bitrate;
  gint current_bitrate;

  gint max_bitrate;
  gint min_bitrate;

  /* EOS went through the encoder: it has been drained and, if a new stream
   * arrives, it has to be reset before encoding it */
  gint eos_seen;
  /* Sequence number of the flush events that reset the encoder (0 if none):
   * the encoder forwards the same events, which do not leave the tree bin */
  guint reset_seqnum;
};

static const gchar *
kms_enc_tree_bin_get_name_from_type (EncoderType enc_type)
{
  switch (enc_type) {
    case X265:
      return "x265";
    case AV1:
      return "av1";
    case VP9:
      return "vp9";
    case VP8:
      return "vp8";
    case X264:
      return "x264";
    case OPENH264:
      return "openh264";
    case OPUS:
      return "opus";
    case UNSUPPORTED:
    default:
      return NULL;
  }
}

static void
set_encoder_configuration (GstElement * encoder, GstStructure * codec_configs,
    const gchar * config_name)
{
  if (!codec_configs || !config_name || !encoder) {
    return;
  }

  if (gst_structure_has_field_typed (codec_configs, config_name,
          GST_TYPE_STRUCTURE)) {
    GstStructure *config;
    guint n_props = 0, i;
    GParamSpec **props;

    gst_structure_get (codec_configs, config_name, GST_TYPE_STRUCTURE, &config,
        NULL);

    props =
        g_object_class_list_properties (G_OBJECT_GET_CLASS (encoder), &n_props);
    for (i = 0; i < n_props; i++) {
      const gchar *name = g_param_spec_get_name (props[i]);

      if (gst_structure_has_field (config, name)) {
        GValue final_value = G_VALUE_INIT;
        gchar *st_value;
        const GValue *val;

        val = gst_structure_get_value (config, name);
        st_value = gst_value_serialize (val);
        g_value_init (&final_value, props[i]->value_type);

        GST_DEBUG_OBJECT (encoder,
            "Trying to configure property: %s with value %s", name, st_value);

        if (gst_value_deserialize (&final_value, st_value)) {
          g_object_set_property (G_OBJECT (encoder), name, &final_value);
        } else {
          GST_WARNING_OBJECT (encoder, "Property %s cannot be configured to %s",
              name, st_value);
        }

        g_free (st_value);
        g_value_reset (&final_value);
      }
    }
    g_free (props);

    gst_structure_free (config);
  }
}

static void
configure_encoder (GstElement * encoder, EncoderType type,
    GstStructure * codec_configs)
{
  GST_DEBUG ("Configure encoder: %" GST_PTR_FORMAT, encoder);
  switch (type) {
    case X265:
    {
      /* *INDENT-OFF* */
      g_object_set (G_OBJECT (encoder),
                    "speed-preset", /* veryfast */ 3,
                    "key-int-max", 60,
                    "tune", /* zero-latency */ 4,
                    NULL);
      /* *INDENT-ON* */
      break;
    }
    case AV1:
    {
      /* *INDENT-OFF* */
      g_object_set (G_OBJECT (encoder),
                    "threads", 1,
                    "cpu-used", 4,
                    "end-usage", /* cbr */ 1,
                    "usage-profile", /* realtime */ 1,
                    "keyframe-mode", /* auto */ 1,
                    "keyframe-max-dist", /* 90 frames*/ 90,
                    "qos", TRUE,
                    NULL);
      /* *INDENT-ON* */
      break;
    }
    case VP9:
    {
      /* *INDENT-OFF* */
      g_object_set (G_OBJECT (encoder),
                    "deadline", G_GINT64_CONSTANT (200000),
                    "threads", 1,
                    "cpu-used", 16,
                    "resize-allowed", TRUE,
                    "end-usage", /* cbr */ 1,
                    NULL);
      /* *INDENT-ON* */
      break;
    }
    case VP8:
    {
      /* *INDENT-OFF* */
      g_object_set (G_OBJECT (encoder),
                    "deadline", G_GINT64_CONSTANT (200000),
                    "threads", 1,
                    "cpu-used", 16,
                    "resize-allowed", TRUE,
                    "end-usage", /* cbr */ 1,
                    NULL);
      /* *INDENT-ON* */
      break;
    }
    case X264:
    {
      /* *INDENT-OFF* */
      g_object_set (G_OBJECT (encoder),
                    "speed-preset", /* veryfast */ 3,
                    "threads", (guint) 1,
                    "key-int-max", 60,
                    "tune", /* zero-latency */ 4,
                    NULL);
      /* *INDENT-ON* */
      break;
    }
    case OPENH264:
    {
      /* *INDENT-OFF* */
      g_object_set (G_OBJECT (encoder),
                    "rate-control", /* bitrate */ 1,
                    NULL);
      /* *INDENT-ON* */
      break;
    }
    case OPUS:
    {
      g_object_set (G_OBJECT (encoder), "inband-fec", TRUE,
          "perfect-timestamp", TRUE, NULL);
      break;
    }
    default:
      GST_DEBUG ("Codec %" GST_PTR_FORMAT
          " not configured because it is not supported", encoder);
      break;
  }
  set_encoder_configuration (encoder, codec_configs,
      kms_enc_tree_bin_get_name_from_type (type));
}

static void
kms_enc_tree_bin_set_encoder_type (KmsEncTreeBin * self)
{
  gchar *name;

  g_object_get (self->priv->enc, "name", &name, NULL);

  if (g_str_has_prefix (name, "x265enc")) {
    self->priv->enc_type = X265;
  } else if (g_str_has_prefix (name, "vp8enc")) {
    self->priv->enc_type = VP8;
  } else if (g_str_has_prefix (name, "vp9enc")) {
    self->priv->enc_type = VP9;
  } else if (g_str_has_prefix (name, "x264enc")) {
    self->priv->enc_type = X264;
  } else if (g_str_has_prefix (name, "openh264enc")) {
    self->priv->enc_type = OPENH264;
  } else if (g_str_has_prefix (name, "av1enc")) {
    self->priv->enc_type = AV1;
  } else if (g_str_has_prefix (name, "opusenc")) {
    self->priv->enc_type = OPUS;
  } else {
    self->priv->enc_type = UNSUPPORTED;
  }

  g_free (name);
}

static gboolean
kms_enc_tree_bin_caps_are_h265 (const GstCaps * caps)
{
  return gst_caps_get_size (caps) > 0 &&
      g_strcmp0 (gst_structure_get_name (gst_caps_get_structure (caps, 0)),
      "video/x-h265") == 0;
}

static void
kms_enc_tree_bin_create_encoder_for_caps (KmsEncTreeBin * self,
    const GstCaps * caps, GstStructure * codec_configs)
{
  GList *encoder_list, *filtered_list, *l;
  GstElementFactory *encoder_factory = NULL;

  encoder_list =
      gst_element_factory_list_get_elements (GST_ELEMENT_FACTORY_TYPE_ENCODER,
      GST_RANK_NONE);

  /* HACK: Augment the openh264 rank */
  for (l = encoder_list; l != NULL; l = l->next) {
    encoder_factory = GST_ELEMENT_FACTORY (l->data);

    if (g_str_has_prefix (GST_OBJECT_NAME (encoder_factory), "openh264")) {
      encoder_list = g_list_remove (encoder_list, l->data);
      encoder_list = g_list_prepend (encoder_list, encoder_factory);
      break;
    }
  }

  encoder_factory = NULL;

  /* x265enc can only produce stream-format=byte-stream, but muxers request
   * hvc1. Ignore the bitstream-format fields to find the encoder; a parser
   * after the encoder converts to whatever format is requested downstream. */
  if (kms_enc_tree_bin_caps_are_h265 (caps)) {
    GstStructure *structure;
    GstCaps *caps_copy;

    structure = gst_structure_copy (gst_caps_get_structure (caps, 0));
    gst_structure_remove_fields (structure, "stream-format", "alignment",
        "profile", "level", "tier", NULL);
    caps_copy = gst_caps_new_full (structure, NULL);
    filtered_list = gst_element_factory_list_filter (encoder_list, caps_copy,
        GST_PAD_SRC, FALSE);
    gst_caps_unref (caps_copy);
  } else {
    filtered_list = gst_element_factory_list_filter (encoder_list, caps,
        GST_PAD_SRC, FALSE);
  }

  for (l = filtered_list; l != NULL && encoder_factory == NULL; l = l->next) {
    encoder_factory = GST_ELEMENT_FACTORY (l->data);
    if (gst_element_factory_get_num_pad_templates (encoder_factory) != 2)
      encoder_factory = NULL;
  }

  if (encoder_factory != NULL) {
    self->priv->enc = gst_element_factory_create (encoder_factory, NULL);
    kms_enc_tree_bin_set_encoder_type (self);
    configure_encoder (self->priv->enc, self->priv->enc_type, codec_configs);
  }

  gst_plugin_feature_list_free (filtered_list);
  gst_plugin_feature_list_free (encoder_list);
}

static gint
kms_enc_tree_bin_get_bitrate (KmsEncTreeBin *self)
{
  gint bitrate;

  if (self->priv->remb_bitrate > 0 && self->priv->tag_bitrate > 0) {
    bitrate = KMS_ENC_TREE_BIN_LIMIT (self,
        MIN (self->priv->remb_bitrate, self->priv->tag_bitrate));
    GST_DEBUG_OBJECT (self, "Bitrate = min(WebRTC REMB, GStreamer TAG): %d",
        bitrate);
  } else if (self->priv->remb_bitrate > 0) {
    bitrate = KMS_ENC_TREE_BIN_LIMIT (self, self->priv->remb_bitrate);
    GST_DEBUG_OBJECT (self, "Bitrate = WebRTC REMB: %d", bitrate);
  } else if (self->priv->tag_bitrate > 0) {
    bitrate = KMS_ENC_TREE_BIN_LIMIT (self, self->priv->tag_bitrate);
    GST_DEBUG_OBJECT (self, "Bitrate = GStreamer TAG: %d", bitrate);
  } else {
    bitrate = KMS_ENC_TREE_BIN_LIMIT (self, self->priv->current_bitrate);
    GST_DEBUG_OBJECT (self, "Bitrate = Current value: %d", bitrate);
  }

  self->priv->current_bitrate = bitrate;

  return bitrate;
}

static void
kms_enc_tree_bin_set_target_bitrate (KmsEncTreeBin *self)
{
  const gchar *vpx_property_name = "target-bitrate";
  const gchar *h264_property_name = "bitrate";
  const gchar *h265_property_name = "bitrate";
  const gchar *property_name;

  gint new_bitrate = kms_enc_tree_bin_get_bitrate (self);
  gint kbps_div;
  guint min_bitrate = 0;
  guint br;

  if (new_bitrate <= 0) {
    return;
  }

  switch (self->priv->enc_type) {
    case X265:
      property_name = h265_property_name;
      kbps_div = 1;
      min_bitrate = 1;
      break;
    case VP9:
      property_name = vpx_property_name;
      kbps_div = 1000;
      break;
    case VP8:
      property_name = vpx_property_name;
      kbps_div = 1000;
      break;
    case X264:
      property_name = h264_property_name;
      kbps_div = 1;
      min_bitrate = 1;
      break;
    case OPENH264:
      property_name = h264_property_name;
      kbps_div = 1000;
      break;
    case AV1:
      property_name = vpx_property_name;
      kbps_div = 1;
      break;
    default:
      GST_DEBUG ("Skip setting bitrate, encoder not supported");
      return;
  }

  gint old_bitrate;
  g_object_get (self->priv->enc, property_name, &old_bitrate, NULL);

  if ((gint)(new_bitrate / 1000) == (gint)(old_bitrate / kbps_div)) {
    // Not enough of a difference to grant changing the encoder bitrate.
    return;
  }

  br = new_bitrate * kbps_div / 1000;
  if (br < min_bitrate) {
    br = min_bitrate;
  }
  g_object_set (self->priv->enc, property_name, br, NULL);

  GST_DEBUG_OBJECT (self->priv->enc, "\"%s\" set: %d", property_name,
      new_bitrate);
}

void
kms_enc_tree_bin_set_bitrate (KmsEncTreeBin *self,
    gint target_bitrate,
    gint min_bitrate,
    gint max_bitrate)
{
  // TODO: Think about adding a mutex here
  self->priv->current_bitrate = target_bitrate;
  self->priv->min_bitrate = min_bitrate;
  self->priv->max_bitrate = max_bitrate;

  kms_enc_tree_bin_set_target_bitrate (self);
}

static void
bitrate_callback (RembEventManager * remb_manager, guint bitrate,
    gpointer user_data)
{
  KmsEncTreeBin *self = user_data;

  if (bitrate != 0) {
    self->priv->remb_bitrate = bitrate;
    kms_enc_tree_bin_set_target_bitrate (self);
  }
}

static GstPadProbeReturn
enc_src_flush_probe (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  KmsEncTreeBin *self = data;
  GstEvent *event = gst_pad_probe_info_get_event (info);
  guint seqnum = g_atomic_int_get (&self->priv->reset_seqnum);

  /* Only the flush events of the reset are dropped, not the ones of a seek */
  return (seqnum != 0 && GST_EVENT_SEQNUM (event) == seqnum) ?
      GST_PAD_PROBE_DROP : GST_PAD_PROBE_OK;
}

static GstPadProbeReturn
tag_event_probe (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  GstEvent *event = gst_pad_probe_info_get_event (info);

  if (GST_EVENT_TYPE (event) == GST_EVENT_TAG) {
    KmsEncTreeBin *self = data;
    GstTagList *taglist;
    guint bitrate;

    gst_event_parse_tag (event, &taglist);
    if (gst_tag_list_get_uint (taglist, "bitrate", &bitrate)) {

      self->priv->tag_bitrate = bitrate;
      kms_enc_tree_bin_set_target_bitrate (self);
    }
  }

  return GST_PAD_PROBE_OK;
}

/*
 * An encoder that received EOS has drained its frames and, for some of them
 * (x264enc: the lookahead thread is stopped), cannot encode any more. When
 * the same stream is played again (a PlayerEndpoint after stop and play) the
 * caps are the same, so nothing makes the encoder to be configured again.
 * When a new stream starts after an EOS, the encoder is reset with a flush
 * that is sent to its sink pad, and its src pad does not forward it: the
 * elements that follow have seen the EOS and the new stream-start, which is
 * all that they need, and a flush there would drop what is in flight.
 */
static GstPadProbeReturn
enc_sink_event_probe (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  KmsEncTreeBin *self = data;
  GstEvent *event = gst_pad_probe_info_get_event (info);

  if (GST_EVENT_TYPE (event) == GST_EVENT_EOS) {
    g_atomic_int_set (&self->priv->eos_seen, TRUE);
  } else if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP) {
    /* A flush of the stream (a seek) resets the encoder by itself; not the
     * ones of the reset below */
    if (GST_EVENT_SEQNUM (event) !=
        (guint32) g_atomic_int_get (&self->priv->reset_seqnum)) {
      g_atomic_int_set (&self->priv->eos_seen, FALSE);
    }
  } else if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START
      && g_atomic_int_compare_and_exchange (&self->priv->eos_seen, TRUE,
          FALSE)) {
    GstEvent *start = gst_event_new_flush_start ();
    GstEvent *stop = gst_event_new_flush_stop (FALSE);
    guint seqnum = gst_util_seqnum_next ();

    GST_DEBUG_OBJECT (self, "New stream after EOS, resetting the encoder");

    gst_event_set_seqnum (start, seqnum);
    gst_event_set_seqnum (stop, seqnum);
    g_atomic_int_set (&self->priv->reset_seqnum, seqnum);
    gst_pad_send_event (pad, start);
    gst_pad_send_event (pad, stop);
    g_atomic_int_set (&self->priv->reset_seqnum, 0);
  }

  return GST_PAD_PROBE_OK;
}

/*
 * FIXME: This is a hack to make x264 work.
 *
 * We have notice that x264 doesn't work if width or height is odd,
 * so we force a rescale increasing one pixel that dimension
 * when we detect this situation.
 */
static GstPadProbeReturn
check_caps_probe (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  int width, height;
  GstCaps *filter_caps, *caps;
  GstElement *element;
  GstStructure *st;
  gboolean needs_filter = FALSE;
  GstEvent *event = gst_pad_probe_info_get_event (info);

  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS) {
    return GST_PAD_PROBE_OK;
  }

  gst_event_parse_caps (event, &caps);

  st = gst_caps_get_structure (caps, 0);

  gst_structure_get (st, "width", G_TYPE_INT, &width, NULL);
  gst_structure_get (st, "height", G_TYPE_INT, &height, NULL);

  if (width % 2) {
    GST_WARNING ("Width is odd");
    needs_filter = TRUE;
    width--;
  }

  if (height % 2) {
    GST_WARNING ("Height is odd");
    needs_filter = TRUE;
    height--;
  }

  if (!needs_filter)
    return GST_PAD_PROBE_OK;

  filter_caps = gst_caps_from_string ("video/x-raw,format=I420");

  gst_caps_set_simple (filter_caps, "width", G_TYPE_INT, width, NULL);
  gst_caps_set_simple (filter_caps, "height", G_TYPE_INT, height, NULL);

  element = gst_pad_get_parent_element (pad);
  g_object_set (element, "caps", filter_caps, NULL);
  gst_caps_unref (filter_caps);
  g_object_unref (element);

  return GST_PAD_PROBE_OK;
}

/*
 * x265enc cannot be initialized when the input caps have a variable framerate
 * (framerate=0/1, or no framerate at all): libx265 fails with "Frame rate
 * numerator and denominator must be specified". WebRTC/RTP sources usually
 * negotiate exactly that. The other encoders used here (x264enc, openh264enc,
 * vp9enc, av1enc) accept it, so only x265 needs this.
 *
 * Instead of adding a videorate (which would duplicate/drop frames and add
 * latency) we only rewrite the framerate field in the caps event that reaches
 * the encoder. Buffer timestamps are not touched.
 *
 * Known limitation: libx265 rate control uses this framerate, so with it fixed
 * to 30 the real bitrate scales with real_fps / 30 (measured: target 500 kbps
 * gives ~180 kbps at 10 fps and ~1010 kbps at 60 fps).
 */
#define X265_DEFAULT_FRAMERATE_N 30

static GstPadProbeReturn
x265_framerate_probe (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  GstEvent *event = gst_pad_probe_info_get_event (info);
  GstEvent *new_event;
  GstCaps *caps;
  GstStructure *st;
  gint num = 0, den = 1;

  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS) {
    return GST_PAD_PROBE_OK;
  }

  gst_event_parse_caps (event, &caps);
  st = gst_caps_get_structure (caps, 0);

  if (gst_structure_get_fraction (st, "framerate", &num, &den) && num != 0) {
    return GST_PAD_PROBE_OK;
  }

  GST_INFO ("Variable framerate in caps, using %d/1 for x265enc: %"
      GST_PTR_FORMAT, X265_DEFAULT_FRAMERATE_N, caps);

  caps = gst_caps_copy (caps);
  gst_caps_set_simple (caps, "framerate", GST_TYPE_FRACTION,
      X265_DEFAULT_FRAMERATE_N, 1, NULL);
  new_event = gst_event_new_caps (caps);
  gst_event_set_seqnum (new_event, gst_event_get_seqnum (event));
  info->data = new_event;
  gst_caps_unref (caps);
  gst_event_unref (event);

  return GST_PAD_PROBE_OK;
}

static gboolean
kms_enc_tree_bin_configure (KmsEncTreeBin * self, const GstCaps * caps,
    GstStructure * codec_configs)
{
  KmsTreeBin *tree_bin = KMS_TREE_BIN (self);
  GstElement *rate, *convert, *mediator, *output_tee, *capsfilter = NULL;
  GstElement *queue;
  GstPad *enc_src, *enc_sink;

  kms_enc_tree_bin_create_encoder_for_caps (self, caps, codec_configs);

  if (self->priv->enc == NULL) {
    GST_WARNING_OBJECT (self,
        "No encoder plugin found for caps: %" GST_PTR_FORMAT, caps);
    return FALSE;
  }

  GST_DEBUG_OBJECT (self,
      "Encoder plugin found: %" GST_PTR_FORMAT " for caps: %" GST_PTR_FORMAT,
      self->priv->enc, caps);

  kms_enc_tree_bin_set_target_bitrate (self);

  enc_src = gst_element_get_static_pad (self->priv->enc, "src");
  self->priv->remb_manager = kms_utils_remb_event_manager_create (enc_src);
  kms_utils_remb_event_manager_set_callback (self->priv->remb_manager,
      bitrate_callback, self, NULL);
  gst_pad_add_probe (enc_src, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
      tag_event_probe, self, NULL);
  gst_pad_add_probe (enc_src, GST_PAD_PROBE_TYPE_EVENT_FLUSH,
      enc_src_flush_probe, self, NULL);
  g_object_unref (enc_src);

  enc_sink = gst_element_get_static_pad (self->priv->enc, "sink");
  /* EVENT_DOWNSTREAM does not include the flush events */
  gst_pad_add_probe (enc_sink, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM |
      GST_PAD_PROBE_TYPE_EVENT_FLUSH, enc_sink_event_probe, self, NULL);
  g_object_unref (enc_sink);

  rate = kms_utils_create_rate_for_caps (caps, GST_DEFAULT_NAME);
  convert = kms_utils_create_convert_for_caps (caps, GST_DEFAULT_NAME);
  mediator = kms_utils_create_mediator_element (caps, GST_DEFAULT_NAME);
  queue = kms_utils_element_factory_make ("queue", GST_DEFAULT_NAME);
  g_object_set (queue, "leaky", 2, "max-size-time", LEAKY_TIME, NULL);

  if (rate) {
    gst_bin_add (GST_BIN (self), rate);
  }
  gst_bin_add_many (GST_BIN (self), convert, mediator, queue, self->priv->enc,
      NULL);
  gst_element_sync_state_with_parent (self->priv->enc);
  gst_element_sync_state_with_parent (queue);
  gst_element_sync_state_with_parent (mediator);
  gst_element_sync_state_with_parent (convert);
  if (rate) {
    gst_element_sync_state_with_parent (rate);
  }
  if (self->priv->enc_type == X265) {
    self->priv->parser =
        kms_utils_element_factory_make ("h265parse", GST_DEFAULT_NAME);

    gst_bin_add (GST_BIN (self), self->priv->parser);
    gst_element_sync_state_with_parent (self->priv->parser);

    enc_sink = gst_element_get_static_pad (self->priv->enc, "sink");
    gst_pad_add_probe (enc_sink, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
        x265_framerate_probe, NULL, NULL);
    g_object_unref (enc_sink);
  }

  // FIXME: This is a hack to avoid an error on x264enc that does not work
  // properly with some raw formats, this should be fixed in gstreamer
  // but until this is done this hack makes it work.
  // x265enc also needs it: otherwise videoconvert may negotiate 4:4:4 and the
  // result would be an H265 main-444 stream that most players cannot decode.
  if (self->priv->enc_type == X264 || self->priv->enc_type == X265) {
    GstCaps *filter_caps = gst_caps_from_string ("video/x-raw,format=I420");
    GstPad *sink;

    capsfilter = kms_utils_element_factory_make ("capsfilter", GST_DEFAULT_NAME);
    sink = gst_element_get_static_pad (capsfilter, "sink");
    gst_pad_add_probe (sink, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
        check_caps_probe, NULL, NULL);
    g_object_unref (sink);

    g_object_set (capsfilter, "caps", filter_caps, NULL);
    gst_caps_unref (filter_caps);

    gst_bin_add (GST_BIN (self), capsfilter);
    gst_element_sync_state_with_parent (capsfilter);
  }

  if (rate) {
    kms_tree_bin_set_input_element (tree_bin, rate);
  } else {
    kms_tree_bin_set_input_element (tree_bin, convert);
  }
  output_tee = kms_tree_bin_get_output_tee (tree_bin);
  if (rate) {
    gst_element_link (rate, convert);
  }
  if (self->priv->enc_type == X264) {
    gst_element_link_many (convert, mediator, capsfilter, queue,
        self->priv->enc, output_tee, NULL);
  } else if (self->priv->enc_type == X265) {
    gst_element_link_many (convert, mediator, capsfilter, queue,
        self->priv->enc, self->priv->parser, output_tee, NULL);
  } else {
    gst_element_link_many (convert, mediator, queue, self->priv->enc,
        output_tee, NULL);
  }

  return TRUE;
}

KmsEncTreeBin *
kms_enc_tree_bin_new (const GstCaps * caps, gint target_bitrate,
    gint min_bitrate, gint max_bitrate, GstStructure * codec_configs)
{
  KmsEncTreeBin *enc;

  // FIXME: Consider withcing to a an encodebin2 element
  enc = g_object_new (KMS_TYPE_ENC_TREE_BIN, NULL);
  enc->priv->max_bitrate = max_bitrate;
  enc->priv->min_bitrate = min_bitrate;
  target_bitrate = KMS_ENC_TREE_BIN_LIMIT (enc, target_bitrate);
  enc->priv->current_bitrate = target_bitrate;

  if (!kms_enc_tree_bin_configure (enc, caps, codec_configs)) {
    g_object_unref (enc);
    return NULL;
  }

  return enc;
}

static void
kms_enc_tree_bin_init (KmsEncTreeBin * self)
{
  self->priv = KMS_ENC_TREE_BIN_GET_PRIVATE (self);

  self->priv->remb_manager = NULL;

  self->priv->remb_bitrate = -1;
  self->priv->tag_bitrate = -1;
  self->priv->current_bitrate = -1;

  self->priv->max_bitrate = G_MAXINT;
  self->priv->min_bitrate = 0;
}

static void
kms_enc_tree_bin_dispose (GObject * object)
{
  KmsEncTreeBin *self = KMS_ENC_TREE_BIN (object);

  GST_DEBUG_OBJECT (object, "dispose");

  if (self->priv->remb_manager) {
    kms_utils_remb_event_manager_destroy (self->priv->remb_manager);
    self->priv->remb_manager = NULL;
  }

  /* chain up */
  G_OBJECT_CLASS (kms_enc_tree_bin_parent_class)->dispose (object);
}

static void
kms_enc_tree_bin_class_init (KmsEncTreeBinClass * klass)
{
  GObjectClass *gobject_class = G_OBJECT_CLASS (klass);
  GstElementClass *gstelement_class = GST_ELEMENT_CLASS (klass);

  gst_element_class_set_details_simple (gstelement_class,
      "EncTreeBin",
      "Generic",
      "Bin to encode and distribute encoding media.",
      "Miguel París Díaz <mparisdiaz@gmail.com>");

  GST_DEBUG_CATEGORY_INIT (GST_CAT_DEFAULT, GST_DEFAULT_NAME, 0,
      GST_DEFAULT_NAME);

  gobject_class->dispose = kms_enc_tree_bin_dispose;

  g_type_class_add_private (klass, sizeof (KmsEncTreeBinPrivate));
}
