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

#include "kmswebrtcbaseconnection.h"
#include <commons/kmsstats.h>
#include "kmsiceniceagent.h"
#include "kmswebrtcdtlsconnectionstate.h"
#include "kmswebrtctransport.h"

#include <string.h> // strlen()

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#define GST_CAT_DEFAULT kmswebrtcbaseconnection
GST_DEBUG_CATEGORY_STATIC (GST_CAT_DEFAULT);
#define GST_DEFAULT_NAME "kmswebrtcbaseconnection"

G_DEFINE_TYPE (KmsWebRtcBaseConnection, kms_webrtc_base_connection,
    G_TYPE_OBJECT);

enum
{
  PROP_0,
  PROP_ICE_AGENT,
  PROP_STREAM_ID
};

enum
{
  SIGNAL_ON_DTLS_CONNECTION_STATE_CHANGED,
  LAST_SIGNAL
};

static guint kms_webrtc_base_connection_signals[LAST_SIGNAL] = { 0 };


typedef struct _DtlsConnectionSourceData
{
  KmsRefStruct ref;
  KmsWebRtcBaseConnection *self;
  KmsWebRtcTransport *tr;
  GstElement *element;
  gchar *dtls_component;
} DtlsConnectionSourceData;


gboolean
kms_webrtc_base_connection_configure (KmsWebRtcBaseConnection * self,
    KmsIceBaseAgent * agent, const gchar * name)
{
  self->agent = g_object_ref (agent);
  self->name = g_strdup (name);

  self->stream_id =
      kms_ice_base_agent_add_stream (agent, self->name, self->min_port,
      self->max_port);

  if (self->stream_id == NULL) {
    GST_ERROR_OBJECT (self, "Cannot add stream for %s.", self->name);
    return FALSE;
  }

  return TRUE;
}

static gchar *kms_webrtc_base_connection_get_certificate_pem_default
    (KmsWebRtcBaseConnection * self)
{
  KmsWebRtcBaseConnectionClass *klass =
      KMS_WEBRTC_BASE_CONNECTION_CLASS (G_OBJECT_GET_CLASS (self));

  if (klass->get_certificate_pem ==
      kms_webrtc_base_connection_get_certificate_pem_default) {
    GST_WARNING_OBJECT (self,
        "%s does not reimplement 'get_certificate_pem'",
        G_OBJECT_CLASS_NAME (klass));
  }

  return NULL;
}

static void
kms_webrtc_base_connection_finalize (GObject * object)
{
  KmsWebRtcBaseConnection *self = KMS_WEBRTC_BASE_CONNECTION (object);

  GST_DEBUG_OBJECT (self, "finalize");

  kms_ice_base_agent_remove_stream (self->agent, self->stream_id);
  g_free (self->name);
  g_free (self->stream_id);
  g_clear_object (&self->agent);
  if (self->expected_peer_fingerprints != NULL) {
    g_ptr_array_unref (self->expected_peer_fingerprints);
  }
  g_slist_free_full (self->dtls_components,
      (GDestroyNotify) kms_ref_struct_unref);
  g_rec_mutex_clear (&self->mutex);

  /* chain up */
  G_OBJECT_CLASS (kms_webrtc_base_connection_parent_class)->finalize (object);
}

static void
kms_webrtc_base_connection_init (KmsWebRtcBaseConnection * self)
{
  g_rec_mutex_init (&self->mutex);
  self->stats_enabled = FALSE;
}

static void
kms_webrtc_base_connection_set_latency_callback_default (KmsIRtpConnection *
    obj, BufferLatencyCallback cb, gpointer user_data)
{
  KmsWebRtcBaseConnection *self = KMS_WEBRTC_BASE_CONNECTION (obj);

  self->cb = cb;
  self->user_data = user_data;
}

static void
kms_webrtc_base_connection_collect_latency_stats_default (KmsIRtpConnection *
    obj, gboolean enable)
{
  KmsWebRtcBaseConnection *self = KMS_WEBRTC_BASE_CONNECTION (obj);

  self->stats_enabled = enable;
}

static void
kms_webrtc_base_connection_get_property (GObject * object,
    guint prop_id, GValue * value, GParamSpec * pspec)
{
  KmsWebRtcBaseConnection *self = KMS_WEBRTC_BASE_CONNECTION (object);

  KMS_WEBRTC_BASE_CONNECTION_LOCK (self);

  switch (prop_id) {
    case PROP_ICE_AGENT:
      g_value_set_object (value, self->agent);
      break;
    case PROP_STREAM_ID:
      g_value_set_string (value, self->stream_id);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
  }

  KMS_WEBRTC_BASE_CONNECTION_UNLOCK (self);
}

static void
kms_webrtc_base_connection_class_init (KmsWebRtcBaseConnectionClass * klass)
{
  GObjectClass *gobject_class;

  gobject_class = G_OBJECT_CLASS (klass);
  gobject_class->finalize = kms_webrtc_base_connection_finalize;
  gobject_class->get_property = kms_webrtc_base_connection_get_property;

  klass->get_certificate_pem =
      kms_webrtc_base_connection_get_certificate_pem_default;

  klass->set_latency_callback =
      kms_webrtc_base_connection_set_latency_callback_default;
  klass->collect_latency_stats =
      kms_webrtc_base_connection_collect_latency_stats_default;

  g_object_class_install_property (gobject_class, PROP_ICE_AGENT,
      g_param_spec_object ("ice-agent", "Ice agent",
          "The Ice agent.", KMS_TYPE_ICE_BASE_AGENT,
          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));

  g_object_class_install_property (gobject_class, PROP_STREAM_ID,
      g_param_spec_string ("stream-id", "Stream identifier",
          "The stream identifier.", NULL,
          G_PARAM_READABLE | G_PARAM_STATIC_STRINGS));

   /**
   * KmsWebrtcBaseConnection::on-dtls-connection-state-changed
   * @self: the object which received the signal
   * @stream_id: The ID of the stream
   * @dtls_object: The dtls component raising the signal
   * @connection_id: GStreamer connection Id
   * @state: The #DtlsConnectionState of the component
   *
   * This signal is fired whenever a component's DTLS connection state changes
   */
  kms_webrtc_base_connection_signals[SIGNAL_ON_DTLS_CONNECTION_STATE_CHANGED] =
      g_signal_new ("on-dtls-connection-state-changed",
      G_OBJECT_CLASS_TYPE (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
      G_TYPE_NONE, 4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_UINT,
      G_TYPE_INVALID);


  GST_DEBUG_CATEGORY_INIT (GST_CAT_DEFAULT, GST_DEFAULT_NAME, 0,
      GST_DEFAULT_NAME);
}

gchar *
kms_webrtc_base_connection_get_certificate_pem (KmsWebRtcBaseConnection * self)
{
  KmsWebRtcBaseConnectionClass *klass =
      KMS_WEBRTC_BASE_CONNECTION_CLASS (G_OBJECT_GET_CLASS (self));

  return klass->get_certificate_pem (self);
}

/**
 * Split comma-separated string.
 */
static GSList *
kms_webrtc_base_connection_split_comma (const gchar * str)
{
  if (str == NULL) {
    return NULL;
  }

  // str == "A, B,C"

  gchar **arr = g_strsplit_set (str, " ,", -1);

  // arr[0] == "A"
  // arr[1] == ""
  // arr[2] == "B"
  // arr[3] == "C"
  // arr[4] == NULL

  GSList *list = NULL;

  for (int i = 0; arr[i] != NULL; ++i) {
    if (strlen (arr[i]) == 0) {
      // arr[i] == ""
      g_free (arr[i]);
      continue;
    }

    list = g_slist_append (list, arr[i]);
  }

  g_free (arr);

  return list;
}

/**
 * Add new local IP address to NiceAgent instance.
 */
static void
kms_webrtc_base_connection_agent_add_net_addr (const gchar * net_name,
    NiceAgent * agent)
{
  NiceAddress *nice_address = nice_address_new ();
  gchar *ip_address = nice_interfaces_get_ip_for_interface ((gchar *)net_name);

  nice_address_set_from_string (nice_address, ip_address);
  nice_agent_add_local_address (agent, nice_address);

  GST_INFO_OBJECT (agent, "Added local address: %s", ip_address);

  nice_address_free (nice_address);
  g_free (ip_address);
}

void
kms_webrtc_base_connection_set_network_ifs_info (KmsWebRtcBaseConnection *
    self, const gchar * net_names)
{
  if (KMS_IS_ICE_NICE_AGENT (self->agent)) {
    KmsIceNiceAgent *nice_agent = KMS_ICE_NICE_AGENT (self->agent);
    NiceAgent *agent = kms_ice_nice_agent_get_agent (nice_agent);

    GSList *net_list = kms_webrtc_base_connection_split_comma (
        net_names);

    if (net_list != NULL) {
      g_slist_foreach (net_list,
          (GFunc) kms_webrtc_base_connection_agent_add_net_addr,
          agent);
    }

    g_slist_free_full (net_list, g_free);
  }
}

void
kms_webrtc_base_connection_set_ice_tcp (KmsWebRtcBaseConnection *self,
    gboolean ice_tcp)
{
  if (KMS_IS_ICE_NICE_AGENT (self->agent)) {
    KmsIceNiceAgent *nice_agent = KMS_ICE_NICE_AGENT (self->agent);
    g_object_set (
        kms_ice_nice_agent_get_agent (nice_agent), "ice-tcp", ice_tcp, NULL);
  }
}

void
kms_webrtc_base_connection_set_stun_server_info (KmsWebRtcBaseConnection * self,
    const gchar * ip, guint port)
{
  // TODO: This code should be independent of the type of ice agent
  if (KMS_IS_ICE_NICE_AGENT (self->agent)) {
    KmsIceNiceAgent *nice_agent = KMS_ICE_NICE_AGENT (self->agent);

    g_object_set (kms_ice_nice_agent_get_agent (nice_agent),
        "stun-server", ip, "stun-server-port", port, NULL);
  }
}

void
kms_webrtc_base_connection_set_relay_info (KmsWebRtcBaseConnection * self,
    const gchar * server_ip,
    guint server_port,
    const gchar * username, const gchar * password, TurnProtocol type)
{
  KmsIceRelayServerInfo info;

  info.server_ip = server_ip;
  info.server_port = server_port;
  info.username = username;
  info.password = password;
  info.type = type;
  info.stream_id = self->stream_id;

  kms_ice_base_agent_add_relay_server (self->agent, info);
}

void
kms_webrtc_base_connection_set_latency_callback (KmsIRtpConnection * self,
    BufferLatencyCallback cb, gpointer user_data)
{
  KmsWebRtcBaseConnectionClass *klass =
      KMS_WEBRTC_BASE_CONNECTION_CLASS (G_OBJECT_GET_CLASS (self));

  klass->set_latency_callback (self, cb, user_data);
}

void
kms_webrtc_base_connection_collect_latency_stats (KmsIRtpConnection * self,
    gboolean enable)
{
  KmsWebRtcBaseConnectionClass *klass =
      KMS_WEBRTC_BASE_CONNECTION_CLASS (G_OBJECT_GET_CLASS (self));

  klass->collect_latency_stats (self, enable);
}


void
kms_webrtc_base_connection_set_expected_peer_fingerprints (
    KmsWebRtcBaseConnection * self, const gchar * const *fingerprints,
    gboolean append)
{
  GPtrArray *array;
  guint i;

  g_return_if_fail (fingerprints != NULL);

  KMS_WEBRTC_BASE_CONNECTION_LOCK (self);
  if (append && self->expected_peer_fingerprints != NULL) {
    array = g_ptr_array_ref (self->expected_peer_fingerprints);
  } else {
    array = g_ptr_array_new_with_free_func (g_free);
  }

  for (i = 0; fingerprints[i] != NULL; i++) {
    GST_DEBUG_OBJECT (self, "Expected DTLS peer fingerprint: %s",
        fingerprints[i]);
    g_ptr_array_add (array, g_strdup (fingerprints[i]));
  }
  if (i == 0) {
    GST_DEBUG_OBJECT (self, "No expected DTLS peer fingerprint");
  }

  if (array != self->expected_peer_fingerprints) {
    if (self->expected_peer_fingerprints != NULL) {
      g_ptr_array_unref (self->expected_peer_fingerprints);
    }
    self->expected_peer_fingerprints = array;
  } else {
    g_ptr_array_unref (array);
  }
  KMS_WEBRTC_BASE_CONNECTION_UNLOCK (self);
}

/* Hash functions that RFC 8122 allows, except the broken MD2 and MD5 */
static const EVP_MD *
fingerprint_hash_function (const gchar * name)
{
  if (g_ascii_strcasecmp (name, "sha-1") == 0) {
    return EVP_sha1 ();
  } else if (g_ascii_strcasecmp (name, "sha-224") == 0) {
    return EVP_sha224 ();
  } else if (g_ascii_strcasecmp (name, "sha-256") == 0) {
    return EVP_sha256 ();
  } else if (g_ascii_strcasecmp (name, "sha-384") == 0) {
    return EVP_sha384 ();
  } else if (g_ascii_strcasecmp (name, "sha-512") == 0) {
    return EVP_sha512 ();
  }

  return NULL;
}

/* 'fingerprint' is "<hash function> <hex bytes separated by colons>" */
static gboolean
certificate_matches_fingerprint (X509 * cert, const gchar * fingerprint)
{
  gchar **parts;
  gchar *stripped;
  const EVP_MD *md;
  guchar digest[EVP_MAX_MD_SIZE];
  guint digest_len = 0, i;
  GString *hex;
  gboolean match = FALSE;

  /* Tolerate blanks around the value, such as in "a=fingerprint: sha-256 .." */
  stripped = g_strstrip (g_strdup (fingerprint));
  parts = g_strsplit_set (stripped, " \t", 2);
  g_free (stripped);
  if (parts[0] == NULL || parts[1] == NULL) {
    goto end;
  }

  md = fingerprint_hash_function (g_strstrip (parts[0]));
  if (md == NULL) {
    GST_DEBUG ("Unsupported fingerprint hash function: '%s'", parts[0]);
    goto end;
  }

  if (X509_digest (cert, md, digest, &digest_len) != 1) {
    goto end;
  }

  hex = g_string_sized_new (digest_len * 3);
  for (i = 0; i < digest_len; i++) {
    g_string_append_printf (hex, i == 0 ? "%02X" : ":%02X", digest[i]);
  }
  /* The hex digits are case insensitive */
  match = g_ascii_strcasecmp (hex->str, g_strstrip (parts[1])) == 0;
  g_string_free (hex, TRUE);

end:
  g_strfreev (parts);

  return match;
}

/* Hash functions in order of preference: SHA-256 is the one that RFC 8122,
 * section 5, prefers. Returns -1 if it is not supported. */
static gint
fingerprint_hash_rank (const gchar * fingerprint)
{
  static const gchar *const preferred[] =
      { "sha-256", "sha-384", "sha-512", "sha-224", "sha-1" };
  gchar *stripped = g_strstrip (g_strdup (fingerprint));
  gchar **parts = g_strsplit_set (stripped, " \t", 2);
  gint rank = -1;
  guint i;

  for (i = 0; parts[0] != NULL && i < G_N_ELEMENTS (preferred); i++) {
    if (g_ascii_strcasecmp (parts[0], preferred[i]) == 0) {
      rank = i;
      break;
    }
  }

  g_strfreev (parts);
  g_free (stripped);

  return rank;
}

/* RFC 8122, section 5.1: out of the fingerprints that the peer offers, only
 * the ones that use the most preferred hash function are considered, and the
 * certificate has to match one of them. The others are not looked at, so that
 * a peer cannot pick the weakest or the only one that it can forge. Hash
 * functions that are not supported are ignored when choosing; if there is no
 * supported one, nothing matches. */
static gboolean
peer_certificate_matches (const gchar * peer_pem, GPtrArray * fingerprints)
{
  X509 *cert;
  BIO *bio;
  gboolean match = FALSE;
  gint best_rank = -1;
  guint i;

  for (i = 0; i < fingerprints->len; i++) {
    gint rank = fingerprint_hash_rank (g_ptr_array_index (fingerprints, i));

    if (rank >= 0 && (best_rank < 0 || rank < best_rank)) {
      best_rank = rank;
    }
  }

  if (best_rank < 0) {
    return FALSE;
  }

  bio = BIO_new_mem_buf (peer_pem, -1);
  if (bio == NULL) {
    return FALSE;
  }

  cert = PEM_read_bio_X509 (bio, NULL, NULL, NULL);
  BIO_free (bio);
  if (cert == NULL) {
    ERR_clear_error ();
    return FALSE;
  }

  for (i = 0; i < fingerprints->len && !match; i++) {
    const gchar *fingerprint = g_ptr_array_index (fingerprints, i);

    if (fingerprint_hash_rank (fingerprint) == best_rank) {
      match = certificate_matches_fingerprint (cert, fingerprint);
    }
  }

  X509_free (cert);

  return match;
}

static void emit_dtls_state (KmsWebRtcBaseConnection * conn,
    DtlsConnectionSourceData * data, GObject * object, guint state);

/* Checks 'peer_pem' against the expected fingerprints and opens or closes the
 * transport accordingly. If the remote SDP announced no fingerprint the peer
 * is accepted without verification. If it announced some, one of them has to
 * match; fingerprints with a hash function that is not supported (such as
 * MD5), or that are empty, never match, so a peer that only announces those
 * is rejected: it asked for verification and it cannot be done. 'closed' tells
 * whether an open transport has been closed by this call. */
static gboolean
verify_peer_pem (KmsWebRtcBaseConnection * self, KmsWebRtcTransport * tr,
    const gchar * peer_pem, gboolean * closed)
{
  GPtrArray *expected = NULL;
  gboolean match = FALSE, unverified = FALSE;
  guint i;

  KMS_WEBRTC_BASE_CONNECTION_LOCK (self);
  if (self->expected_peer_fingerprints != NULL) {
    expected = g_ptr_array_new_with_free_func (g_free);
    for (i = 0; i < self->expected_peer_fingerprints->len; i++) {
      g_ptr_array_add (expected,
          g_strdup (g_ptr_array_index (self->expected_peer_fingerprints, i)));
    }
  }
  KMS_WEBRTC_BASE_CONNECTION_UNLOCK (self);

  if (expected != NULL && expected->len == 0) {
    /* Backwards compatibility: a remote SDP without any fingerprint has
     * always been accepted, so the peer is not verified. Whether there are
     * fingerprints is a property of the SDP, not of the peer. */
    match = TRUE;
    unverified = TRUE;
    if (!kms_webrtc_transport_is_peer_verified (tr)) {
      GST_WARNING_OBJECT (self, "Remote SDP has no DTLS fingerprint; "
          "peer certificate not verified");
    }
  } else if (expected == NULL) {
    /* No SDP has been processed yet: nothing to compare with */
    GST_WARNING_OBJECT (self, "No remote SDP has been processed yet");
  } else if (peer_pem == NULL) {
    GST_WARNING_OBJECT (self, "The DTLS peer did not present a certificate");
  } else {
    match = peer_certificate_matches (peer_pem, expected);
    if (!match) {
      GST_WARNING_OBJECT (self,
          "The certificate of the DTLS peer does not match any fingerprint of "
          "the remote SDP");
    }
  }

  if (kms_webrtc_transport_set_peer_verified (tr, match)) {
    if (match) {
      GST_DEBUG_OBJECT (self, unverified ? "DTLS peer accepted unverified" :
          "DTLS peer verified");
    } else if (closed != NULL) {
      *closed = TRUE;
    }
  }

  if (expected != NULL) {
    g_ptr_array_unref (expected);
  }
  /* Do not leave errors in the queue of the thread of gst-dtls */
  ERR_clear_error ();

  return match;
}

/* NOTE: This reads the certificate from the DTLS decoder, so it has to be
 * called from the threads of gst-dtls: from the "on-key-set" signal, that is,
 * in the thread of the DTLS handshake and with the mutex of the DTLS
 * connection taken, and from the notification of the connection state. Do not
 * call anything from here that waits for a DTLS element or for another thread
 * that may be using it, or the locks will be inverted. The certificate is
 * kept in the transport, and later checks (kms_webrtc_base_connection_
 * recheck_peers) use that copy and never touch the DTLS elements.
 *
 * Known limitation: a new SDP that arrives while the initial handshake is in
 * progress can race with this check, and the check of the last one to run
 * wins. Live renegotiation is not reachable in KMS today (the rtpbin refuses
 * to process an SDP twice), so there is no generation counter. */
gboolean
kms_webrtc_base_connection_verify_peer (KmsWebRtcBaseConnection * self,
    KmsWebRtcTransport * tr)
{
  GstElement *dtls_decoder = tr->src->dtlssrtpdec;
  gchar *peer_pem = NULL;
  gboolean match;

  if (g_object_class_find_property (G_OBJECT_GET_CLASS (dtls_decoder),
          "peer-pem") == NULL) {
    GST_WARNING_OBJECT (self, "The DTLS decoder does not expose 'peer-pem'");
  } else {
    g_object_get (dtls_decoder, "peer-pem", &peer_pem, NULL);
    kms_webrtc_transport_set_peer_pem (tr, peer_pem);
  }

  match = verify_peer_pem (self, tr, peer_pem, NULL);
  g_free (peer_pem);

  return match;
}

/* A new negotiation replaced the expected fingerprints: the transports that
 * were already connected have to hold up against the new ones, because the
 * DTLS association stays as it is. If the certificate in use is not announced
 * any more, close the transport and report it, once per DTLS component. A new
 * SDP without fingerprints does not close it: without fingerprints the peer is
 * not verified.
 * Not covered by an automated check: the endpoint cannot process an SDP twice
 * in a live session (it asks the rtpbin for pads that already exist). */
void
kms_webrtc_base_connection_recheck_peers (KmsWebRtcBaseConnection * self)
{
  GSList *l, *components = NULL, *trs = NULL;

  KMS_WEBRTC_BASE_CONNECTION_LOCK (self);
  for (l = self->dtls_components; l != NULL; l = l->next) {
    DtlsConnectionSourceData *data = l->data;

    components = g_slist_prepend (components,
        kms_ref_struct_ref (KMS_REF_STRUCT_CAST (data)));
    if (g_slist_find (trs, data->tr) == NULL) {
      trs = g_slist_prepend (trs, data->tr);
    }
  }
  KMS_WEBRTC_BASE_CONNECTION_UNLOCK (self);

  for (l = trs; l != NULL; l = l->next) {
    KmsWebRtcTransport *tr = l->data;
    gboolean closed = FALSE;
    gchar *pem;
    GSList *c;

    if (!kms_webrtc_transport_is_peer_verified (tr)) {
      continue;
    }

    pem = kms_webrtc_transport_dup_peer_pem (tr);
    verify_peer_pem (self, tr, pem, &closed);
    g_free (pem);

    if (!closed) {
      continue;
    }

    /* Tell it for every DTLS component of the transport */
    for (c = components; c != NULL; c = c->next) {
      DtlsConnectionSourceData *data = c->data;

      if (data->tr == tr) {
        emit_dtls_state (self, data, G_OBJECT (data->element),
            DTLS_CONNECTION_STATE_FAILED);
      }
    }
  }

  g_slist_free_full (components, (GDestroyNotify) kms_ref_struct_unref);
  g_slist_free (trs);
}

static void
emit_dtls_state (KmsWebRtcBaseConnection * conn,
    DtlsConnectionSourceData * data, GObject * object, guint state)
{
  gchar *conn_id = NULL;

  g_object_get (object, "connection-id", &conn_id, NULL);
  g_signal_emit (G_OBJECT (conn),
      kms_webrtc_base_connection_signals
      [SIGNAL_ON_DTLS_CONNECTION_STATE_CHANGED], 0, conn->stream_id,
      data->dtls_component, conn_id, state);
  g_free (conn_id);
}

static void
dtls_component_connection_state_cb (GObject * object, GParamSpec * pspec,
    DtlsConnectionSourceData *data)
{
  KmsWebRtcBaseConnection *conn = data->self;
  GValue state_value = { 0 };
  GValue connection_id_value = { 0 };
  GType connection_state_type = g_type_from_name ("GstDtlsConnectionState");
  guint state;
  const gchar *conn_id;

	g_value_init (&state_value, connection_state_type);
	g_value_init (&connection_id_value, G_TYPE_STRING);

  g_object_get_property(object, "connection-state", &state_value);
  g_object_get_property(object, "connection-id", &connection_id_value);
  state = g_value_get_enum (&state_value);
  conn_id = g_value_get_string(&connection_id_value);

  if (state == DTLS_CONNECTION_STATE_CONNECTED &&
      !kms_webrtc_base_connection_verify_peer (conn, data->tr)) {
    /* The handshake succeeded, but with a peer that the remote SDP does not
     * vouch for */
    state = DTLS_CONNECTION_STATE_FAILED;
  }

  g_signal_emit (G_OBJECT (conn),
        kms_webrtc_base_connection_signals[SIGNAL_ON_DTLS_CONNECTION_STATE_CHANGED], 0,
        conn->stream_id, data->dtls_component, conn_id, state);

  g_value_unset(&state_value);
  g_value_unset(&connection_id_value);
}

static void
dtls_connection_source_data_destroy (DtlsConnectionSourceData * data, GClosure * closure)
{
  g_free(data->dtls_component);

  g_slice_free (DtlsConnectionSourceData, data);
}


static DtlsConnectionSourceData *
dtls_connection_source_data_new (KmsWebRtcBaseConnection * self, KmsWebRtcTransport *tr, const gchar *component, const gchar *direction)
{
  DtlsConnectionSourceData *data;

  data = g_slice_new0 (DtlsConnectionSourceData);


  kms_ref_struct_init (KMS_REF_STRUCT_CAST (data),
      (GDestroyNotify) dtls_connection_source_data_destroy);

  data->self = self;
  data->tr = tr;
  data->dtls_component = g_strconcat("[", component, "/", direction, "]", NULL);

  return data;
}


void kms_webrtc_base_connection_add_dtls_component (KmsWebRtcBaseConnection * self,
    KmsWebRtcTransport *tr, GstElement *dtls_component, const gchar *component,
    const gchar *direction)
{
  DtlsConnectionSourceData* data = dtls_connection_source_data_new(self, tr, component, direction);

  data->element = dtls_component;
  KMS_WEBRTC_BASE_CONNECTION_LOCK (self);
  self->dtls_components = g_slist_prepend (self->dtls_components,
      KMS_REF_STRUCT_CAST (data));  /* the creation reference */
  KMS_WEBRTC_BASE_CONNECTION_UNLOCK (self);

  g_signal_connect_data (dtls_component, "notify::connection-state",
      G_CALLBACK (dtls_component_connection_state_cb),
      kms_ref_struct_ref (KMS_REF_STRUCT_CAST (data)),
      (GClosureNotify) kms_ref_struct_unref, 0);      
}
