/*
 * (C) Copyright 2026 Kurento (http://kurento.org/)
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


/* A Composite must output video and audio from the moment in which its first
 * HubPort is handled, even if no HubPort sends media to it. The mixer builds
 * its elements while the pipeline is already playing, so starting them in the
 * wrong order is a race that stops the output only from time to time: that is
 * why this test repeats the same steps with many mixers. */

#include <gst/check/gstcheck.h>
#include <gst/gst.h>

#define KMS_ELEMENT_PAD_TYPE_AUDIO 1
#define KMS_ELEMENT_PAD_TYPE_VIDEO 2

#define ROUNDS 10
#define MIXERS 10
#define OUTPUT_TIMEOUT (10 * G_TIME_SPAN_SECOND)

typedef struct _TestMixer
{
  GstElement *pipeline;
  GstElement *mixer;
  GstElement *hubport;
  gint handler_id;
  gint video_buffers;
  gint audio_buffers;
} TestMixer;

static GstPadProbeReturn
count_buffer_probe (GstPad * pad, GstPadProbeInfo * info, gpointer counter)
{
  g_atomic_int_inc ((gint *) counter);
  return GST_PAD_PROBE_OK;
}

static void
hubport_pad_added (GstElement * hubport, GstPad * pad, gpointer user_data)
{
  TestMixer *test = user_data;
  gboolean is_video = g_str_has_prefix (GST_OBJECT_NAME (pad), "video_src");
  gboolean is_audio = g_str_has_prefix (GST_OBJECT_NAME (pad), "audio_src");
  GstElement *fakesink;
  GstPad *sinkpad;

  if (gst_pad_get_direction (pad) != GST_PAD_SRC || (!is_video && !is_audio)) {
    return;
  }

  fakesink = gst_element_factory_make ("fakesink", NULL);
  g_object_set (fakesink, "async", FALSE, "sync", FALSE, NULL);
  gst_bin_add (GST_BIN (test->pipeline), fakesink);

  sinkpad = gst_element_get_static_pad (fakesink, "sink");
  gst_pad_add_probe (sinkpad, GST_PAD_PROBE_TYPE_BUFFER, count_buffer_probe,
      is_video ? &test->video_buffers : &test->audio_buffers, NULL);
  gst_element_sync_state_with_parent (fakesink);
  fail_unless (gst_pad_link (pad, sinkpad) == GST_PAD_LINK_OK);
  g_object_unref (sinkpad);
}

static void
request_output (TestMixer * test, gint type)
{
  gchar *padname = NULL;

  g_signal_emit_by_name (test->hubport, "request-new-pad", type, NULL,
      GST_PAD_SRC, &padname);
  fail_if (padname == NULL);
  g_free (padname);
}

static void
test_mixer_start (TestMixer * test)
{
  memset (test, 0, sizeof (*test));
  test->pipeline = gst_pipeline_new (NULL);
  gst_element_set_state (test->pipeline, GST_STATE_PLAYING);

  /* Same order as MediaPipelineImpl::addElement() */
  test->mixer = gst_element_factory_make ("compositemixer", NULL);
  fail_if (test->mixer == NULL);
  g_object_set (test->mixer, "width", 160, "height", 120, NULL);
  gst_bin_add (GST_BIN (test->pipeline), test->mixer);
  gst_element_sync_state_with_parent (test->mixer);

  test->hubport = gst_element_factory_make ("hubport", NULL);
  fail_if (test->hubport == NULL);
  g_signal_connect (test->hubport, "pad-added",
      G_CALLBACK (hubport_pad_added), test);
  gst_bin_add (GST_BIN (test->pipeline), test->hubport);
  gst_element_sync_state_with_parent (test->hubport);

  g_signal_emit_by_name (test->mixer, "handle-port", test->hubport,
      &test->handler_id);
  fail_if (test->handler_id < 0);

  request_output (test, KMS_ELEMENT_PAD_TYPE_VIDEO);
  request_output (test, KMS_ELEMENT_PAD_TYPE_AUDIO);
}

static void
test_mixer_stop (TestMixer * test)
{
  g_signal_emit_by_name (test->mixer, "unhandle-port", test->handler_id);

  /* The mixer and the HubPort are linked in both directions, and GstBin warns
   * about loops when it changes the state of its children: remove them first */
  gst_element_set_state (test->mixer, GST_STATE_NULL);
  gst_element_set_state (test->hubport, GST_STATE_NULL);
  gst_bin_remove_many (GST_BIN (test->pipeline), test->mixer, test->hubport,
      NULL);

  gst_element_set_state (test->pipeline, GST_STATE_NULL);
  gst_object_unref (test->pipeline);
}

GST_START_TEST (output_without_inputs)
{
  gint round, i, no_video = 0, no_audio = 0;

  /* Only the output matters here. GstCheck aborts on any warning, and the
   * agnosticbin can still give one, very rarely, if its tee gets a new pad
   * while it forwards the first events. */
  _gst_check_expecting_log = TRUE;

  for (round = 0; round < ROUNDS; round++) {
    TestMixer tests[MIXERS];
    gint64 deadline;

    for (i = 0; i < MIXERS; i++) {
      test_mixer_start (&tests[i]);
    }

    deadline = g_get_monotonic_time () + OUTPUT_TIMEOUT;

    for (i = 0; i < MIXERS; i++) {
      while ((g_atomic_int_get (&tests[i].video_buffers) == 0 ||
              g_atomic_int_get (&tests[i].audio_buffers) == 0) &&
          g_get_monotonic_time () < deadline) {
        g_usleep (10 * G_TIME_SPAN_MILLISECOND);
      }
      no_video += g_atomic_int_get (&tests[i].video_buffers) == 0;
      no_audio += g_atomic_int_get (&tests[i].audio_buffers) == 0;
    }

    for (i = 0; i < MIXERS; i++) {
      test_mixer_stop (&tests[i]);
    }
  }

  fail_if (no_video > 0 || no_audio > 0,
      "Of %d mixers, %d have no video output and %d have no audio output",
      ROUNDS * MIXERS, no_video, no_audio);
}

GST_END_TEST
/*
 * End of test cases
 */
static Suite *
composite_mixer_start_suite (void)
{
  Suite *s = suite_create ("compositemixer_start");
  TCase *tc_chain = tcase_create ("element");

  suite_add_tcase (s, tc_chain);
  tcase_set_timeout (tc_chain, 150);
  tcase_add_test (tc_chain, output_without_inputs);

  return s;
}

GST_CHECK_MAIN (composite_mixer_start);
