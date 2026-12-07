/*
;    Project:       Open Vehicle Monitor System
;    Date:          14th March 2017
;
;    Changes:
;    1.0  Initial release
;
;    (C) 2011       Michael Stegen / Stegen Electronics
;    (C) 2011-2017  Mark Webb-Johnson
;    (C) 2011        Sonny Chen @ EPRO/DX
;
; Permission is hereby granted, free of charge, to any person obtaining a copy
; of this software and associated documentation files (the "Software"), to deal
; in the Software without restriction, including without limitation the rights
; to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
; copies of the Software, and to permit persons to whom the Software is
; furnished to do so, subject to the following conditions:
;
; The above copyright notice and this permission notice shall be included in
; all copies or substantial portions of the Software.
;
; THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
; IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
; FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
; AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
; LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
; OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
; THE SOFTWARE.
*/

#include "ovms_log.h"
static const char *TAG = "ovms-server-v3";

#include <string.h>
#include <stdint.h>
#include <vector>
#include <algorithm>
#include "ovms_server_v3.h"
#include "ovms_utils.h"
#include "buffered_shell.h"
#include "ovms_command.h"
#include "ovms_metrics.h"
#include "metrics_standard.h"
#include "esp_system.h"              // <- for esp_random() (jitter)
#include "id_filter.h"               // <- use IdFilter for pattern matching
#if CONFIG_MG_ENABLE_SSL
  #include "ovms_tls.h"
#endif
#include "mg_version.h"

OvmsServerV3 *MyOvmsServerV3 = NULL;
size_t MyOvmsServerV3Modifier = 0;
size_t MyOvmsServerV3Reader = 0;

bool OvmsServerV3ReaderCallback(OvmsNotifyType* type, OvmsNotifyEntry* entry)
  {
  if (MyOvmsServerV3)
    return MyOvmsServerV3->IncomingNotification(type, entry);
  else
    return true; // No server v3 running, so just discard
  }

bool OvmsServerV3ReaderFilterCallback(OvmsNotifyType* type, const char* subtype)
  {
  if (MyOvmsServerV3)
    return MyOvmsServerV3->NotificationFilter(type, subtype);
  else
    return false;
  }

static void OvmsServerV3MongooseCallback(struct mg_connection *nc, int ev, void *ev_data)
  {
  switch (ev)
    {
    case MG_EV_CONNECT:
      {
      // TCP connection established. Initialise TLS if this is an mqtts:// URL.
      ESP_LOGI(TAG, "Connection successful");
#if CONFIG_MG_ENABLE_SSL
      if (MyOvmsServerV3 && MyOvmsServerV3->m_tls)
        {
        struct mg_tls_opts tlsopts;
        memset(&tlsopts, 0, sizeof(tlsopts));
        tlsopts.ca = mg_str(MyOvmsTLS.GetTrustedList());
        tlsopts.name = mg_str(MyOvmsServerV3->m_server.c_str());
        // MQTT mTLS, as in the pre-Mongoose-7 code: present a client
        // certificate to brokers that require one. Mongoose 7's mg_tls_opts
        // take the PEM contents (not a file path), so load the files.
        extram::string clientcert, clientkey;
        if ((load_file("/store/tls/serverv3_client.crt", clientcert) == 0) &&
            (load_file("/store/tls/serverv3_client.key", clientkey) == 0))
          {
          tlsopts.cert = mg_str(clientcert.c_str());
          tlsopts.key = mg_str(clientkey.c_str());
          ESP_LOGI(TAG, "Using MQTT mTLS client certificate authentication");
          }
        mg_tls_init(nc, &tlsopts);
        }
#endif
      }
      break;
    case MG_EV_ERROR:
      {
      const char *err_msg = (const char *) ev_data;
      ESP_LOGW(TAG, "Connection failed: %s", err_msg ? err_msg : "(unknown error)");
      if (MyOvmsServerV3)
        {
        StandardMetrics.ms_s_v3_connected->SetValue(false);
        StandardMetrics.ms_s_v3_peers->SetValue(0);
        MyOvmsServerV3->SetStatus("Error: Connection failed", true, OvmsServerV3::WaitReconnect);
        MyOvmsServerV3->m_connretry = 60;
        }
      }
      break;
    case MG_EV_MQTT_OPEN:
      {
      // Mongoose passes a pointer to the CONNACK return code (uint8_t)
      int connack_status_code = ev_data ? (int) *((uint8_t *) ev_data) : -1;
      ESP_LOGV(TAG, "OvmsServerV3MongooseCallback(MG_EV_MQTT_OPEN)");
      if (connack_status_code != 0)
        {
        ESP_LOGE(TAG, "Got mqtt connection error: %d", connack_status_code);
        if (MyOvmsServerV3)
          {
          MyOvmsServerV3->Disconnect();
          MyOvmsServerV3->m_connection_counter = 0;
          if (connack_status_code == 0x03) // server unavailable
            {
            // Server side issue:
            MyOvmsServerV3->SetStatus("Server temporarily unavailable", true, OvmsServerV3::WaitReconnect);
            MyOvmsServerV3->m_connretry = 30;
            }
          else
            {
            // Auth issue, user needs to fix config, suspend reconnect to avoid IP blocking:
            MyOvmsServerV3->SetStatus("Authentication error (wrong user/password/client ID)", true, OvmsServerV3::Disconnected);
            MyOvmsServerV3->m_connretry = -1;
            MyNotify.NotifyStringf("alert", "server.v3.auth.failure",
              "Incorrect server V3 login credentials or client ID (MQTT CONNACK return code 0x%02X)\n"
              "V3 server connection suspended, verify configuration",
              connack_status_code);
            }
          }
        }
      else
        {
        if (MyOvmsServerV3)
          {
          MyOvmsServerV3->m_sendall = true;
          MyOvmsServerV3->m_notify_info_pending = true;
          MyOvmsServerV3->m_notify_error_pending = true;
          MyOvmsServerV3->m_notify_alert_pending = true;
          MyOvmsServerV3->m_notify_data_pending = true;
          MyOvmsServerV3->m_notify_data_waitcomp = 0;
          MyOvmsServerV3->m_notify_data_waittype = NULL;
          MyOvmsServerV3->m_notify_data_waitentry = NULL;
          StandardMetrics.ms_s_v3_connected->SetValue(true);
          MyOvmsServerV3->SetStatus("OVMS V3 MQTT login successful", false, OvmsServerV3::Connected);
          MyOvmsServerV3->m_connect_jitter = -1; // reset: allow new jitter selection in next network phase
          }
        }
      }
      break;
    case MG_EV_MQTT_MSG:
      {
      struct mg_mqtt_message *mm = (struct mg_mqtt_message *) ev_data;
      if (mm && mm->cmd == MQTT_CMD_PUBLISH)
        {
        ESP_LOGV(TAG, "OvmsServerV3MongooseCallback(MG_EV_MQTT_MSG)");
        std::string msg_topic(mm->topic.buf, mm->topic.len);
        std::string msg_payload(mm->data.buf, mm->data.len);
        ESP_LOGI(TAG, "Incoming message %s: %s", msg_topic.c_str(), msg_payload.c_str());
        if (MyOvmsServerV3)
          {
          if (MyOvmsServerV3->m_mgconn == nc)
            MyOvmsServerV3->NoteReceive();
          MyOvmsServerV3->IncomingMsg(msg_topic, msg_payload);
#ifdef CONFIG_OVMS_SC_JAVASCRIPT_DUKTAPE
          MyOvmsServerV3->CheckDuktapeJobsCompleted();
#endif
          }
        }
      }
      break;
    case MG_EV_MQTT_CMD:
      {
      struct mg_mqtt_message *mm = (struct mg_mqtt_message *) ev_data;
      if (!mm) break;
      switch (mm->cmd)
        {
        case MQTT_CMD_CONNACK:
          {
          // MQTT 5: the CONNACK carries the broker's topic alias capacity.
          // Iterate the properties with upstream's public iterator; for
          // MQTT 3.1.1 there are none and the maximum stays 0 (no aliasing).
          uint16_t alias_max = 0;
          struct mg_mqtt_prop prop;
          size_t ofs = 0;
          while ((ofs = mg_mqtt_next_prop(mm, &prop, ofs)) > 0)
            {
            if (prop.id == MQTT_PROP_TOPIC_ALIAS_MAXIMUM)
              {
              alias_max = (uint16_t) prop.iv;
              break;
              }
            }
          if (MyOvmsServerV3 && MyOvmsServerV3->m_mgconn == nc)
            MyOvmsServerV3->MQTT5Connack(alias_max);
          break;
          }
        case MQTT_CMD_PUBACK:
          {
          ESP_LOGV(TAG, "OvmsServerV3MongooseCallback(MQTT_CMD_PUBACK)");
          ESP_LOGI(TAG, "Message publishing acknowledged (msg_id: %d)", mm->id);
          if (MyOvmsServerV3) MyOvmsServerV3->NoteReceive();
          break;
          }
        case MQTT_CMD_PUBREC:
          {
          // Mongoose 7.x automatically answers PUBREC with PUBREL; we only
          // need to track our own outgoing QoS 2 publishes here.
          ESP_LOGV(TAG, "OvmsServerV3MongooseCallback(MQTT_CMD_PUBREC)");
          if (MyOvmsServerV3)
            {
            MyOvmsServerV3->NoteReceive();
            MyOvmsServerV3->IncomingPubRec(mm->id);
            }
          break;
          }
        case MQTT_CMD_PUBREL:
          {
          ESP_LOGV(TAG, "OvmsServerV3MongooseCallback(MQTT_CMD_PUBREL)");
          if (MyOvmsServerV3) MyOvmsServerV3->NoteReceive();
          break;
          }
        case MQTT_CMD_PUBCOMP:
          {
          ESP_LOGV(TAG, "OvmsServerV3MongooseCallback(MQTT_CMD_PUBCOMP)");
          if (MyOvmsServerV3) MyOvmsServerV3->NoteReceive();
          break;
          }
        case MQTT_CMD_SUBACK:
          {
          ESP_LOGV(TAG, "OvmsServerV3MongooseCallback(MQTT_CMD_SUBACK)");
          ESP_LOGI(TAG, "Subscription acknowledged");
          if (MyOvmsServerV3) MyOvmsServerV3->NoteReceive();
          break;
          }
        case MQTT_CMD_PINGRESP:
          {
          if (MyOvmsServerV3) MyOvmsServerV3->NoteReceive();
          break;
          }
        default:
          break;
        }
      }
      break;
    case MG_EV_CLOSE:
      {
      ESP_LOGV(TAG, "OvmsServerV3MongooseCallback(MG_EV_CLOSE)");
      if (MyOvmsServerV3 && MyOvmsServerV3->m_mgconn)
        {
        // unexpected close event, schedule reconnect:
        MyOvmsServerV3->Disconnect();
        MyOvmsServerV3->m_connretry = 60;
        MyOvmsServerV3->m_connection_counter = 0;
        }
      }
      break;
    default:
      break;
    }
  }


OvmsServerV3::OvmsServerV3(const char* name)
  : OvmsServer(name), m_metrics_filter(TAG), m_metrics_priority(TAG), m_metrics_immediately(TAG)
  {
  if (MyOvmsServerV3Modifier == 0)
    {
    MyOvmsServerV3Modifier = MyMetrics.RegisterModifier();
    ESP_LOGI(TAG, "OVMS Server V3 registered metric modifier is #%d",MyOvmsServerV3Modifier);
    }

  m_state = Undefined;
  m_last_rx = 0;
  m_connected_since = 0;
  m_probe_sent = false;
  SetStatus("Server has been started", false, WaitNetwork);
  m_connretry = 0;
  m_connection_counter = 0;
  m_mgconn = NULL;
  m_sendall = false;
  m_lasttx = 0;
  m_lasttx_sendall = 0;
  m_lasttx_priority = 0;
  m_peers = 0;
  m_updatetime_idle = 600;
  m_updatetime_connected = 10;
  m_updatetime_on = 5;  
  m_updatetime_awake = 60;
  m_updatetime_charging = 10;
  m_updatetime_sendall = 1200;
  m_updatetime_keepalive = 29*60;
  m_updatetime_probe = 60;
  m_liveness_enabled = false;
  m_legacy_event_topic = true;
  m_retain_depth_limit = false;
  m_mqtt5 = false;
  m_mqtt5_aliasing = false;
  m_mqtt5_alias_max = 0;
  m_mqtt5_alias_next = 1;
  m_notify_info_pending = false;
  m_notify_error_pending = false;
  m_notify_alert_pending = false;
  m_notify_data_pending = false;
  m_notify_data_waitcomp = 0;
  m_notify_data_waittype = NULL;
  m_notify_data_waitentry = NULL;
  m_connection_available = false;
  m_conn_stable_wait = 10;          // seconds network must be stable before first connect
  m_conn_jitter_max  = 5;           // max random extra seconds
  m_connect_jitter   = -1;          // -1 = not yet chosen
  m_updatetime_priority = false;
  m_updatetime_immediately = false;
  m_ota_paused = false;
  m_have_immediately = false;
  m_max_per_call_sendall = 100;      // max messages to send per Ticker1 call in sendall mode, default 100
  m_max_per_call_modified = 150;     // max messages to send per Ticker1 call in modified mode, default 150
  m_eventqueue = xQueueCreate(CONFIG_OVMS_HW_EVENT_QUEUE_SIZE, sizeof(const char*));

  ESP_LOGI(TAG, "OVMS Server v3 running");

  #undef bind  // Kludgy, but works
  using std::placeholders::_1;
  using std::placeholders::_2;
  MyMetrics.RegisterListener(TAG, "*", std::bind(&OvmsServerV3::MetricModified, this, _1));

  if (MyOvmsServerV3Reader == 0)
    {
    MyOvmsServerV3Reader = MyNotify.RegisterReader("ovmsv3", COMMAND_RESULT_VERBOSE, std::bind(OvmsServerV3ReaderCallback, _1, _2),
                                                   true, std::bind(OvmsServerV3ReaderFilterCallback, _1, _2));
    }
  else
    {
    MyNotify.RegisterReader(MyOvmsServerV3Reader, "ovmsv3", COMMAND_RESULT_VERBOSE, std::bind(OvmsServerV3ReaderCallback, _1, _2),
                            true, std::bind(OvmsServerV3ReaderFilterCallback, _1, _2));
    }

  // init event listener:
  MyEvents.RegisterEvent(TAG,"network.up", std::bind(&OvmsServerV3::NetUp, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"network.down", std::bind(&OvmsServerV3::NetDown, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"network.reconfigured", std::bind(&OvmsServerV3::NetReconfigured, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"network.mgr.init", std::bind(&OvmsServerV3::NetmanInit, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"network.mgr.stop", std::bind(&OvmsServerV3::NetmanStop, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"ticker.1", std::bind(&OvmsServerV3::Ticker1, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"ticker.60", std::bind(&OvmsServerV3::Ticker60, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"system.modem.received.ussd", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"config.changed", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"config.mounted", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"location.alert.flatbed.moved", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"location.alert.valet.bounds",  std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"app.connected", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"app.disconnected", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"vehicle.charge.start", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"vehicle.charge.stop", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"vehicle.charge.finished", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"vehicle.awake", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"vehicle.on", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"vehicle.off", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"vehicle.locked", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"vehicle.unlocked", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"server.v3.connected", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"ota.flash.starting", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"ota.flash.done", std::bind(&OvmsServerV3::EventListener, this, _1, _2));
  MyEvents.RegisterEvent(TAG,"ota.flash.abort", std::bind(&OvmsServerV3::EventListener, this, _1, _2));

  // read config:
  ConfigChanged(NULL);

  if (MyNetManager.m_connected_any)
    {
    Connect(); // Kick off the connection
    }
  }

OvmsServerV3::~OvmsServerV3()
  {
  MyMetrics.DeregisterListener(TAG);
  MyEvents.DeregisterEvent(TAG);
  MyNotify.ClearReader(MyOvmsServerV3Reader);
  Disconnect();
#ifdef CONFIG_OVMS_SC_JAVASCRIPT_DUKTAPE
  while (!m_duktape_jobs.empty())
    {
    // delete back to front to minimize potential completion waits
    auto job = m_duktape_jobs.back();
    m_duktape_jobs.pop_back();
    delete job;
    }
#endif
  MyEvents.SignalEvent("server.v3.stopped", NULL);
  }

void OvmsServerV3::TransmitAllMetrics()
  {
  static size_t s_next_index = 0;

  auto mglock = MongooseLock();
  if (!m_mgconn)
    {
    s_next_index = 0;
    return;
    }  
  if (!StandardMetrics.ms_s_v3_connected->AsBool()) return;
  CountClients();

  // Locate starting metric for current index:
  OvmsMetric* m = MyMetrics.m_first;
  size_t pos = 0;
  while (m && pos < s_next_index)
    {
    m = m->m_next;
    pos++;
    }

  // If metrics list shrank (index out of range), restart from beginning:
  if (!m && s_next_index != 0)
    {
    s_next_index = 0;
    m = MyMetrics.m_first;
    pos = 0;
    }

  int sent = 0;
  while (m)
    {
    OvmsMetric* cur = m;
    m = m->m_next;

    // Only count into budget if metric is included:
    const std::string name(cur->m_name);
    const bool included = m_metrics_filter.CheckFilter(name);

    // Clear our modified slot for full-sync pass:
    cur->ClearModified(MyOvmsServerV3Modifier);

    if (included && cur->IsDefined())
      {
      TransmitMetric(cur); // applies filter again internally, harmless
      sent++;
      }

    s_next_index++;
    // Dynamically recalculate m_max_per_call_sendall on each iteration
    if (sent >= m_max_per_call_sendall)
      break;
    }

  if (!m)
    {
    // Completed a full pass
    s_next_index = 0;
    }
  else
    {
    // More remain; hint for rapid continuation (limited by caller behavior)
    m_lasttx_sendall = 0;
    }
  }

void OvmsServerV3::TransmitModifiedMetrics()
  {
  static size_t s_mod_next_index = 0;

  auto mglock = MongooseLock();
  if (!m_mgconn)
    {
    s_mod_next_index = 0;
    return;
    }
  if (!StandardMetrics.ms_s_v3_connected->AsBool()) return;
  CountClients();

  // Locate starting point:
  OvmsMetric* m = MyMetrics.m_first;
  size_t pos = 0;
  while (m && pos < s_mod_next_index)
    {
    m = m->m_next;
    pos++;
    }

  // List shrank? restart:
  if (!m && s_mod_next_index != 0)
    {
    s_mod_next_index = 0;
    m = MyMetrics.m_first;
    pos = 0;
    }

  int sent = 0;
  while (m)
    {
    OvmsMetric* cur = m;
    m = m->m_next;
    // Check & clear modification flag for our modifier slot.
    if (cur->IsModifiedAndClear(MyOvmsServerV3Modifier) && cur->IsDefined())
      {
      TransmitMetric(cur);
      sent++;
      }
    // Advance scan position regardless of modification:
    s_mod_next_index++;

    // Dynamically recalculate m_max_per_call_modified on each iteration
    if (sent >= m_max_per_call_modified)
      break;
    }

  if (!m)
    {
    // Completed full pass; restart next call
    s_mod_next_index = 0;
    }
  else
    {
    m_lasttx = 0;
    }
  }

/**
 * MQTT5Connack: called from the Mongoose callback on reception of the CONNACK,
 * to record the broker's topic alias capacity. The alias map is per
 * connection and starts empty on every (re)connect.
 */
void OvmsServerV3::MQTT5Connack(uint16_t alias_max)
  {
  m_mqtt5_alias_max = alias_max;
  m_mqtt5_aliasing = m_mqtt5 && (alias_max > 0);
  m_mqtt5_alias_map.clear();
  m_mqtt5_alias_next = 1;
  if (m_mqtt5)
    {
    if (m_mqtt5_aliasing)
      ESP_LOGI(TAG, "MQTT5: broker accepts up to %u topic aliases", (unsigned) alias_max);
    else
      ESP_LOGI(TAG, "MQTT5: broker does not support topic aliasing (maximum 0), publishing plain topics");
    }
  }

/**
 * ApplyTopicAlias: app-managed MQTT 5 topic aliasing for the uplink.
 *
 * The first publish of a topic sends the full topic together with a
 * TOPIC_ALIAS property to register the mapping at the broker; subsequent
 * publishes of the same topic carry an empty topic and just the alias id,
 * saving the topic string overhead on every metric/event/notification.
 *
 * Returns:
 *   0: no alias will be used (MQTT 3.1.1, aliasing unsupported, or the
 *      broker's alias pool is exhausted) - publish the plain topic
 *   1: alias newly registered - publish the full topic plus the property
 *   2: alias already registered - publish an empty topic plus the property
 *
 * opts gets the property attached. The topic string is not modified, so
 * callers can keep using it for logging.
 */
int OvmsServerV3::ApplyTopicAlias(const std::string& topic, struct mg_mqtt_opts* opts, struct mg_mqtt_prop* prop)
  {
  if (!m_mqtt5_aliasing || topic.empty())
    return 0;

  auto it = m_mqtt5_alias_map.find(topic);
  if (it == m_mqtt5_alias_map.end())
    {
    // Topic not yet known to the broker: if the alias pool is exhausted,
    // fall back to publishing the plain topic:
    if (m_mqtt5_alias_next > m_mqtt5_alias_max)
      return 0;
    it = m_mqtt5_alias_map.emplace(topic, m_mqtt5_alias_next).first;
    ESP_LOGD(TAG, "MQTT5: topic alias %u registered: %s", (unsigned) m_mqtt5_alias_next, topic.c_str());
    m_mqtt5_alias_next++;
    memset(prop, 0, sizeof(*prop));
    prop->id = MQTT_PROP_TOPIC_ALIAS;
    prop->iv = it->second;
    opts->props = prop;
    opts->num_props = 1;
    return 1;
    }

  // Topic already registered: publish the alias only (empty topic):
  memset(prop, 0, sizeof(*prop));
  prop->id = MQTT_PROP_TOPIC_ALIAS;
  prop->iv = it->second;
  opts->props = prop;
  opts->num_props = 1;
  return 2;
  }

void OvmsServerV3::TransmitMetric(OvmsMetric* metric)
  {
  std::string metric_name(metric->m_name);
  if (!m_metrics_filter.CheckFilter(metric_name))
    return;

  auto mglock = MongooseLock();
  if (!m_mgconn)
    return;

  std::string topic(m_topic_prefix);
  topic.append("metric/");
  topic.append(mqtt_topic(metric_name));

  std::string val = metric->AsString();

  // When retain.depth.limit is enabled, topics with more than 7 slashes (>8 segments)
  // are published without the RETAIN flag. This is required for AWS IoT Core, which
  // rejects retained publishes on topics deeper than 8 segments.
  bool retain = true;
  if (m_retain_depth_limit)
    {
    int slash_count = (int)std::count(topic.begin(), topic.end(), '/');
    retain = (slash_count <= 7);
    }

  struct mg_mqtt_opts pub_opts;
  memset(&pub_opts, 0, sizeof(pub_opts));
  struct mg_mqtt_prop alias_prop;
  int alias = ApplyTopicAlias(topic, &pub_opts, &alias_prop);
  pub_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
  pub_opts.message = mg_str(val.c_str());
  pub_opts.qos = 0;
  pub_opts.retain = retain;
  mg_mqtt_pub(m_mgconn, &pub_opts);
  ESP_LOGV(TAG,"Tx metric %s=%s",topic.c_str(),val.c_str());
  }

void OvmsServerV3::TransmitPriorityMetrics()
  {
    // Default priority metrics (GPS + time)
    const char* s_priority_gps_metrics[] = {
      "v.p.latitude",
      "v.p.longitude",
      "v.p.altitude",
      "v.p.speed",
      "v.p.gpsspeed",
      "m.time.utc",
    };

    const size_t s_priority_gps_metrics_count =
      sizeof(s_priority_gps_metrics) / sizeof(s_priority_gps_metrics[0]);

    auto mglock = MongooseLock();
    if (!m_mgconn) return;
    if (!StandardMetrics.ms_s_v3_connected->AsBool()) return;
    CountClients();

    // Helper to collect what we've already handled to avoid duplicates:
    std::vector<std::string> processed;
    auto already_processed = [&](const std::string& name) {
      return std::find(processed.begin(), processed.end(), name) != processed.end();
    };
    auto mark_processed = [&](const std::string& name) {
      processed.push_back(name);
    };

    auto send_metric_by_name = [&](const std::string& name) {
      if (name.empty() || already_processed(name)) return;
      OvmsMetric* m = MyMetrics.Find(name.c_str());
      if (!m) return;
      if (m->IsModifiedAndClear(MyOvmsServerV3Modifier) && m->IsDefined())
        TransmitMetric(m);
      mark_processed(name);
    };

    // 1) Send defaults:
    for (size_t i = 0; i < s_priority_gps_metrics_count; ++i)
      send_metric_by_name(s_priority_gps_metrics[i]);

    // 2) Add configurable extra priority metrics via IdFilter:
    //    Param: server.v3 / metrics.priority

    for (OvmsMetric* m = MyMetrics.m_first; m; m = m->m_next)
      {
      const std::string mname(m->m_name);
      if (m_metrics_priority.CheckFilter(mname))
        send_metric_by_name(mname);
      }
  }

void OvmsServerV3::TransmitImmediateMetrics()
  {
  if (!m_updatetime_immediately) return;
  if (!m_mgconn) return;
  if (!StandardMetrics.ms_s_v3_connected->AsBool()) return;

  for (OvmsMetric* m = MyMetrics.m_first; m; m = m->m_next)
    {
    if (m->IsDefined() &&
        m->IsModified(MyOvmsServerV3Modifier) &&
        m_metrics_immediately.CheckFilter(m->m_name))
      {
      m->ClearModified(MyOvmsServerV3Modifier);
      TransmitMetric(m);
      }
    }
  }

int OvmsServerV3::TransmitNotificationInfo(OvmsNotifyEntry* entry)
  {
  auto mglock = MongooseLock(1);
  if (!mglock || !m_mgconn)
    return 0;

  std::string topic(m_topic_prefix);
  topic.append("notify/info/");
  topic.append(mqtt_topic(entry->m_subtype));

  const extram::string result = entry->GetValue();

  uint16_t id = NextMsgId();
  struct mg_mqtt_opts pub_opts;
  memset(&pub_opts, 0, sizeof(pub_opts));
  struct mg_mqtt_prop alias_prop;
  int alias = ApplyTopicAlias(topic, &pub_opts, &alias_prop);
  pub_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
  pub_opts.message = mg_str(result.c_str());
  pub_opts.qos = 1;
  pub_opts.retain = false;
  pub_opts.retransmit_id = id;
  mg_mqtt_pub(m_mgconn, &pub_opts);
  ESP_LOGI(TAG,"Tx notify %s=%s",topic.c_str(),result.c_str());
  return id;
  }

int OvmsServerV3::TransmitNotificationError(OvmsNotifyEntry* entry)
  {
  auto mglock = MongooseLock(1);
  if (!mglock || !m_mgconn)
    return 0;

  std::string topic(m_topic_prefix);
  topic.append("notify/error/");
  topic.append(mqtt_topic(entry->m_subtype));

  const extram::string result = entry->GetValue();

  uint16_t id = NextMsgId();
  struct mg_mqtt_opts pub_opts;
  memset(&pub_opts, 0, sizeof(pub_opts));
  struct mg_mqtt_prop alias_prop;
  int alias = ApplyTopicAlias(topic, &pub_opts, &alias_prop);
  pub_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
  pub_opts.message = mg_str(result.c_str());
  pub_opts.qos = 1;
  pub_opts.retain = false;
  pub_opts.retransmit_id = id;
  mg_mqtt_pub(m_mgconn, &pub_opts);
  ESP_LOGI(TAG,"Tx notify %s=%s",topic.c_str(),result.c_str());
  return id;
  }

int OvmsServerV3::TransmitNotificationAlert(OvmsNotifyEntry* entry)
  {
  auto mglock = MongooseLock(1);
  if (!mglock || !m_mgconn)
    return 0;

  std::string topic(m_topic_prefix);
  topic.append("notify/alert/");
  topic.append(mqtt_topic(entry->m_subtype));

  const extram::string result = entry->GetValue();

  uint16_t id = NextMsgId();
  struct mg_mqtt_opts pub_opts;
  memset(&pub_opts, 0, sizeof(pub_opts));
  struct mg_mqtt_prop alias_prop;
  int alias = ApplyTopicAlias(topic, &pub_opts, &alias_prop);
  pub_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
  pub_opts.message = mg_str(result.c_str());
  pub_opts.qos = 1;
  pub_opts.retain = false;
  pub_opts.retransmit_id = id;
  mg_mqtt_pub(m_mgconn, &pub_opts);
  ESP_LOGI(TAG,"Tx notify %s=%s",topic.c_str(),result.c_str());
  return id;
  }

uint16_t OvmsServerV3::TransmitNotificationData(OvmsNotifyEntry* entry)
  {
  auto mglock = MongooseLock(1);
  if (!mglock || !m_mgconn)
    return 0;

  char base[32];
  std::string topic(m_topic_prefix);
  topic.append("notify/data/");
  topic.append(mqtt_topic(entry->m_subtype));
  topic.append("/");
  topic.append(itoa(entry->m_id,base,10));
  topic.append("/");
  uint32_t now = esp_log_timestamp();
  topic.append(itoa(-((int)(now - entry->m_created) / 1000),base,10));

  // terminate payload at first LF:
  extram::string msg = entry->GetValue();
  size_t eol = msg.find('\n');
  if (eol != std::string::npos)
    msg.resize(eol);

  const char* result = msg.c_str();

  uint16_t id = NextMsgId();
  struct mg_mqtt_opts pub_opts;
  memset(&pub_opts, 0, sizeof(pub_opts));
  struct mg_mqtt_prop alias_prop;
  int alias = ApplyTopicAlias(topic, &pub_opts, &alias_prop);
  pub_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
  pub_opts.message = mg_str(result);
  pub_opts.qos = 2;
  pub_opts.retain = false;
  pub_opts.retransmit_id = id;
  mg_mqtt_pub(m_mgconn, &pub_opts);
  ESP_LOGI(TAG,"Tx notify %s=%s msgid=%d",topic.c_str(),result,id);
  return id;
  }

void OvmsServerV3::TransmitPendingNotificationsInfo()
  {
  // Find the type object
  OvmsNotifyType* info = MyNotify.GetType("info");
  if (info == NULL)
    {
    m_notify_info_pending = false;
    return;
    }

  // Find the first entry
  OvmsNotifyEntry* e = info->FirstUnreadEntry(MyOvmsServerV3Reader, 0);
  if (e == NULL)
    {
    m_notify_info_pending = false;
    return;
    }

  if (TransmitNotificationInfo(e))
    info->MarkRead(MyOvmsServerV3Reader, e);
  }

void OvmsServerV3::TransmitPendingNotificationsError()
  {
  // Find the type object
  OvmsNotifyType* error = MyNotify.GetType("error");
  if (error == NULL)
    {
    m_notify_error_pending = false;
    return;
    }

  // Find the first entry
  OvmsNotifyEntry* e = error->FirstUnreadEntry(MyOvmsServerV3Reader, 0);
  if (e == NULL)
    {
    m_notify_error_pending = false;
    return;
    }

  if (TransmitNotificationError(e))
    error->MarkRead(MyOvmsServerV3Reader, e);
  }

void OvmsServerV3::TransmitPendingNotificationsAlert()
  {
  // Find the type object
  OvmsNotifyType* alert = MyNotify.GetType("alert");
  if (alert == NULL)
    {
    m_notify_alert_pending = false;
    return;
    }

  // Find the first entry
  OvmsNotifyEntry* e = alert->FirstUnreadEntry(MyOvmsServerV3Reader, 0);
  if (e == NULL)
    {
    m_notify_alert_pending = false;
    return;
    }

  if (TransmitNotificationAlert(e))
    alert->MarkRead(MyOvmsServerV3Reader, e);
  }

void OvmsServerV3::TransmitPendingNotificationsData()
  {
  if (m_notify_data_waitcomp != 0) return;

  // Find the type object
  OvmsNotifyType* data = MyNotify.GetType("data");
  if (data == NULL)
    {
    m_notify_data_pending = false;
    return;
    }

  // Find the first entry
  OvmsNotifyEntry* e = data->FirstUnreadEntry(MyOvmsServerV3Reader, 0);
  if (e == NULL)
    {
    m_notify_data_pending = false;
    return;
    }

  uint16_t txid = TransmitNotificationData(e);
  if (txid)
    {
    // wait for ack:
    m_notify_data_waittype = data;
    m_notify_data_waitentry = e;
    m_notify_data_waitcomp = txid;
    m_notify_data_pending = false;
    }
  else
    {
    // retry:
    m_notify_data_pending = true;
    }
  }

void OvmsServerV3::IncomingMsg(std::string topic, std::string payload)
  {
  if (topic.compare(0,m_topic_prefix.length(),m_topic_prefix)!=0)
    return;

  topic = topic.substr(m_topic_prefix.length());
  if (topic.compare(0,7,"client/")!=0)
    return;

  topic = topic.substr(7);
  size_t delim = topic.find('/');
  if (delim == std::string::npos)
    return;

  std::string clientid = topic.substr(0,delim);
  topic = topic.substr(delim+1);

  if (topic == "active")
    {
    if ((payload.empty())||(payload=="0"))
      RemoveClient(clientid);
    else
      AddClient(clientid);
    }
  else if (topic.compare(0,8,"command/")==0)
    {
    std::string id = topic.substr(8);
    RunCommand(clientid, id, payload);
    }
  else if (topic.compare(0,10,"jscommand/")==0)
    {
    std::string id = topic.substr(10);
    RunJavascriptCommand(clientid, id, payload);
    }
  else if (topic.compare(0,8,"request/")==0)
    {
    std::string req = topic.substr(8);
    if (req == "metric")
      ProcessClientMetricRequest(clientid, payload);
    else if (req == "config")
      ProcessClientConfigRequest(clientid, payload);
    }
  }

void OvmsServerV3::IncomingPubRec(uint16_t id)
  {
  // Mongoose handles the PUBREL/PUBCOMP handshake automatically (Mongoose 7.x),
  // so we only need to track our own outgoing QoS 2 publish acknowledgements here.
  ESP_LOGD(TAG,"IncomingPubRec msgid=%d", id);
  if ((id == m_notify_data_waitcomp)&&
      (m_notify_data_waittype != NULL)&&
      (m_notify_data_waitentry != NULL))
    {
    m_notify_data_waittype->MarkRead(MyOvmsServerV3Reader, m_notify_data_waitentry);
    m_notify_data_waitcomp = 0;
    m_notify_data_waittype = NULL;
    m_notify_data_waitentry = NULL;
    m_notify_data_pending = true;
    TransmitPendingNotificationsData();
    }
  }

void OvmsServerV3::IncomingEvent(std::string event, void* data)
  {
  if (!m_mgconn) return;
  if (!StandardMetrics.ms_s_v3_connected->AsBool()) return;
  if (m_ota_paused && event.compare(0, 10, "ota.flash.") != 0) return;

  // Queue the event for the next TransmitEvents() run (MG_EV_POLL):
  const char* msg = strdup(event.c_str());
  assert(msg != NULL); // abort on out of memory
  if (xQueueSend(m_eventqueue, &msg, 0) != pdPASS)
    {
    ESP_LOGW(TAG, "IncomingEvent: event '%s' lost, queue full", msg);
    free((void*)msg);
    }
  }

void OvmsServerV3::TransmitEvents()
  {
  const char* msg;
  std::string topic, event;

  // Mongoose lock not needed here for now, as this is only called from MG_EV_POLL
  //auto mglock = MongooseLock();

  bool connected = (m_mgconn && StandardMetrics.ms_s_v3_connected->AsBool());

  while (xQueueReceive(m_eventqueue, &msg, 0) == pdTRUE)
    {
    event.assign(msg);
    free((void*)msg);
    if (!connected) continue;

    topic = m_topic_prefix;
    topic.append("event");

    // Legacy: publish event name on fixed topic
    if (m_legacy_event_topic)
      {
      struct mg_mqtt_opts pub_opts;
      memset(&pub_opts, 0, sizeof(pub_opts));
      struct mg_mqtt_prop alias_prop;
      int alias = ApplyTopicAlias(topic, &pub_opts, &alias_prop);
      pub_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
      pub_opts.message = mg_str(event.c_str());
      pub_opts.qos = 0;
      pub_opts.retain = false;
      mg_mqtt_pub(m_mgconn, &pub_opts);
      }

    // Publish MQTT style event topic, payload reserved for event data serialization:
    topic.append("/");
    topic.append(mqtt_topic(event));
    struct mg_mqtt_opts event_opts;
    memset(&event_opts, 0, sizeof(event_opts));
    struct mg_mqtt_prop alias_prop;
    int alias = ApplyTopicAlias(topic, &event_opts, &alias_prop);
    event_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
    event_opts.qos = 0;
    event_opts.retain = false;
    mg_mqtt_pub(m_mgconn, &event_opts);

    ESP_LOGV(TAG,"Tx event %s",event.c_str());
    }
  }

void OvmsServerV3::ClearEventQueue()
  {
  const char* msg;
  while (xQueueReceive(m_eventqueue, &msg, 0) == pdTRUE)
    {
    free((void*)msg);
    }
  }


void OvmsServerV3::RunCommand(std::string client, std::string id, std::string command)
  {
  ESP_LOGI(TAG,"Run command: %s",command.c_str());

  BufferedShell* bs = new BufferedShell(false, COMMAND_RESULT_NORMAL);
  bs->SetSecure(true); // this is an authorized channel
  bs->ProcessChars(command.c_str(), command.length());
  bs->ProcessChar('\n');
  std::string val; bs->Dump(val);
  delete bs;

  auto mglock = MongooseLock();
  if (!m_mgconn) return;

  std::string topic(m_topic_prefix);
  topic.append("client/");
  topic.append(client);
  topic.append("/response/");
  topic.append(id);
  struct mg_mqtt_opts pub_opts;
  memset(&pub_opts, 0, sizeof(pub_opts));
  struct mg_mqtt_prop alias_prop;
  int alias = ApplyTopicAlias(topic, &pub_opts, &alias_prop);
  pub_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
  pub_opts.message = mg_str(val.c_str());
  pub_opts.qos = 1;
  pub_opts.retain = false;
  pub_opts.retransmit_id = NextMsgId();
  mg_mqtt_pub(m_mgconn, &pub_opts);
  }


void OvmsServerV3::RunJavascriptCommand(std::string client, std::string id, std::string command)
  {
  ESP_LOGI(TAG, "Run Javascript command: %s", command.c_str());
  std::string error = "ERROR: ";

  #ifndef CONFIG_OVMS_SC_JAVASCRIPT_DUKTAPE
    error += "No JavaScript support in firmware";
  #else
    if (!MyDuktape.DukTapeAvailable())
      {
      error += "JavaScript engine not started";
      }
    else
      {
      // Prepare async Javascript execution:
      auto job = new DuktapeEvalJob(command, id, client);
      if (!job)
        {
        error += "Out of memory";
        }
      else if (!job->Dispatch(pdMS_TO_TICKS(50)))
        {
        error += "Duktape queue overflow";
        delete job;
        }
      else
        {
        // The command has been queued for execution by the Duktape task,
        // MG_EV_POLL → CheckDuktapeJobsCompleted() handles sending the result
        ESP_LOGD(TAG, "DuktapeEvalJob client '%s' ID '%s' command '%s' queued",
          client.c_str(), id.c_str(), command.c_str());
        m_duktape_jobs.push_back(job);
        return;
        }
      }
  #endif

  // send error:
  std::string topic(m_topic_prefix);
  topic.append("client/");
  topic.append(client);
  topic.append("/jsresponse/");
  topic.append(id);
  struct mg_mqtt_opts pub_opts;
  memset(&pub_opts, 0, sizeof(pub_opts));
  struct mg_mqtt_prop alias_prop;
  int alias = ApplyTopicAlias(topic, &pub_opts, &alias_prop);
  pub_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
  pub_opts.message = mg_str(error.c_str());
  pub_opts.qos = 1;
  pub_opts.retain = false;
  pub_opts.retransmit_id = NextMsgId();
  mg_mqtt_pub(m_mgconn, &pub_opts);
  }

#ifdef CONFIG_OVMS_SC_JAVASCRIPT_DUKTAPE

void OvmsServerV3::CheckDuktapeJobsCompleted()
  {
  auto it = m_duktape_jobs.begin();
  while (it != m_duktape_jobs.end())
    {
    DuktapeEvalJob *job = *it;
    if (job->CheckComplete())
      {
      std::string client = job->GetClient();
      std::string id = job->GetID();
      std::string output = job->GetOutput();
      ESP_LOGD(TAG, "DuktapeEvalJob client '%s' ID '%s' complete", client.c_str(), id.c_str());
      // send response:
      std::string topic(m_topic_prefix);
      topic.append("client/");
      topic.append(client);
      topic.append("/jsresponse/");
      topic.append(id);
      struct mg_mqtt_opts pub_opts;
      memset(&pub_opts, 0, sizeof(pub_opts));
      struct mg_mqtt_prop alias_prop;
      int alias = ApplyTopicAlias(topic, &pub_opts, &alias_prop);
      pub_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
      pub_opts.message = mg_str(output.c_str());
      pub_opts.qos = 1;
      pub_opts.retain = false;
      pub_opts.retransmit_id = NextMsgId();
      mg_mqtt_pub(m_mgconn, &pub_opts);
      // done:
      delete job;
      it = m_duktape_jobs.erase(it);
      }
    else
      {
      //ESP_LOGV(TAG, "DuktapeEvalJob ID '%s' waiting", job->GetID().c_str());
      ++it;
      }
    }
  }

#endif // CONFIG_OVMS_SC_JAVASCRIPT_DUKTAPE


void OvmsServerV3::AddClient(std::string id)
  {
  auto k = m_clients.find(id);
  if (k == m_clients.end())
    {
    // Create a new client
    m_clients[id] = monotonictime + 120;
    ESP_LOGI(TAG,"MQTT client %s has connected",id.c_str());
    }
  else
    {
    // Update existing client
    k->second = monotonictime + 120;
    }
  CountClients();
  }

void OvmsServerV3::RemoveClient(std::string id)
  {
  auto k = m_clients.find(id);
  if (k != m_clients.end())
    {
    // Remove the specified client
    m_clients.erase(k);
    ESP_LOGI(TAG,"MQTT client %s has disconnected",id.c_str());
    CountClients();
    }
  }

void OvmsServerV3::CountClients()
  {
  for (auto it = m_clients.begin(); it != m_clients.end();)
    {
    if (it->second < monotonictime)
      {
      // Expired, so delete it...
      ESP_LOGI(TAG,"MQTT client %s has timed out",it->first.c_str());
      it = m_clients.erase(it);
      }
    else
      {
      it++;
      }
    }

  int nc = m_clients.size();
  StandardMetrics.ms_s_v3_peers->SetValue(nc);
  if (nc > m_peers)
    ESP_LOGI(TAG, "One or more peers have connected");
  if ((nc == 0)&&(m_peers != 0))
    MyEvents.SignalEvent("app.disconnected",NULL);
  else if ((nc > 0)&&(nc != m_peers))
    MyEvents.SignalEvent("app.connected",NULL);
  if (nc != m_peers)
    m_lasttx = 0; // Our peers have changed, so force a transmission of status messages

  m_peers = nc;
  }

void OvmsServerV3::Connect()
  {
  if (!m_connection_available)
    {
    ESP_LOGE(TAG, "No connection available, waiting for network");
    m_connretry = 10;
    m_connection_counter = 0;
    return;
    }
  m_msgid = 1;
  m_vehicleid = MyConfig.GetParamValue("vehicle", "id");
  m_server = MyConfig.GetParamValue("server.v3", "server");
  m_user = MyConfig.GetParamValue("server.v3", "user");
  m_password = MyConfig.GetParamValue("password", "server.v3");
  m_port = MyConfig.GetParamValue("server.v3", "port");
  m_tls = MyConfig.GetParamValueBool("server.v3","tls", false);
  m_mqtt5 = MyConfig.GetParamValueBool("server.v3","mqtt5", false);

  m_clientid = MyConfig.GetParamValue("server.v3", "clientid");
  if (m_clientid.empty())
    {
    m_clientid = m_vehicleid;
    }

  m_topic_prefix = MyConfig.GetParamValue("server.v3", "topic.prefix", "");
  if(m_topic_prefix.empty())
    {
    m_topic_prefix = std::string("ovms/");
    m_topic_prefix.append(m_user);
    m_topic_prefix.append("/");

    if(!m_vehicleid.empty())
      {
      m_topic_prefix.append(m_vehicleid);
      m_topic_prefix.append("/");
      }
    }

  m_will_topic = std::string(m_topic_prefix);
  m_will_topic.append("metric/s/v3/connected");

  m_conn_topics.clear();
  m_conn_topics.reserve(5);
  m_conn_topics.push_back(m_topic_prefix + "client/+/active");
  m_conn_topics.push_back(m_topic_prefix + "client/+/command/+");
  m_conn_topics.push_back(m_topic_prefix + "client/+/request/metric");
  m_conn_topics.push_back(m_topic_prefix + "client/+/request/config");
  m_conn_topics.push_back(m_topic_prefix + "client/+/jscommand/+");

  if (m_port.empty())
    {
    m_port = (m_tls)?"8883":"1883";
    }

  std::string address(m_server);
  address.append(":");
  address.append(m_port);

  ESP_LOGI(TAG, "Connection is %s:%s %s/%s topic %s",
    m_server.c_str(), m_port.c_str(),
    m_clientid.c_str(), m_user.c_str(),
    m_topic_prefix.c_str());

  if (m_server.empty())
    {
    SetStatus("Error: Parameter server.v3/server must be defined", true, WaitReconnect);
    m_connretry = 20; // Try again in 20 seconds...
    m_connection_counter = 0;
    return;
    }

  SetStatus("Connecting...", false, Connecting);
  auto mglock = MongooseLock();
  struct mg_mgr* mgr = MyNetManager.GetMongooseMgr();

  if (m_tls)
    {
#if CONFIG_MG_ENABLE_SSL
    address.insert(0, "mqtts://");
#else
    ESP_LOGE(TAG, "mg_connect(%s) failed: SSL support disabled", address.c_str());
    SetStatus("Error: Connection failed (SSL support disabled)", true, Undefined);
    return;
#endif
    }
  else
    {
    address.insert(0, "mqtt://");
    }

  ClearEventQueue(); // clear outdated events potentially received during disconnect

  // Topic aliases are scoped to a single connection: start with an empty map
  // and wait for the CONNACK to tell us whether (and how many) the broker
  // accepts.
  m_mqtt5_aliasing = false;
  m_mqtt5_alias_max = 0;
  m_mqtt5_alias_next = 1;
  m_mqtt5_alias_map.clear();

  ESP_LOGI(TAG, "Connecting to %s", address.c_str());

  struct mg_mqtt_opts opts;
  memset(&opts, 0, sizeof(opts));
  opts.clean = true;
  // MQTT 3.1.1 by default; opt in to MQTT 5 (and topic aliasing) with
  // server.v3/mqtt5 = yes once the backend supports it.
  opts.version = m_mqtt5 ? 5 : 4;
  opts.client_id = mg_str(m_clientid.c_str());
  opts.user = mg_str(m_user.c_str());
  opts.pass = mg_str(m_password.c_str());
  opts.keepalive = (uint16_t) m_updatetime_keepalive;
  // Last will: publish "no" on the v3/connected topic when we vanish:
  opts.qos = 0;
  opts.topic = mg_str(m_will_topic.c_str());
  opts.message = mg_str("no");
  opts.retain = true;

  if ((m_mgconn = mg_mqtt_connect(mgr, address.c_str(), &opts, OvmsServerV3MongooseCallback, NULL)) == NULL)
    {
    ESP_LOGE(TAG, "mg_connect(%s) failed", address.c_str());
    m_connretry = 20; // Try again in 20 seconds...
    m_connection_counter = 0;
    return;
    }
  return;
  }

void OvmsServerV3::Disconnect()
  {
  auto mglock = MongooseLock();
  if (m_mgconn)
    {
#if MG_VERSION_NUMBER >= MG_VERSION_VAL(7, 0, 0)
    m_mgconn->is_closing = 1;         // Tell mongoose to close this connection
#else /* MG_VERSION_NUMBER */
    m_mgconn->flags |= MG_F_CLOSE_IMMEDIATELY;
#endif /* MG_VERSION_NUMBER */
    m_mgconn = NULL;
    ClearEventQueue();
    // Alias mappings are per connection; drop them so a reconnect registers
    // fresh aliases (ids may be reassigned to different topics otherwise).
    m_mqtt5_aliasing = false;
    m_mqtt5_alias_max = 0;
    m_mqtt5_alias_next = 1;
    m_mqtt5_alias_map.clear();
    SetStatus("Disconnected from OVMS Server V3", false, Disconnected);
    }
  if (m_connretry > 0) m_connretry = 0;
  m_last_rx = 0;
  m_connected_since = 0;
  m_probe_sent = false;
  StandardMetrics.ms_s_v3_connected->SetValue(false);
  StandardMetrics.ms_s_v3_peers->SetValue(0);
  }

void OvmsServerV3::NoteReceive()
  {
  m_last_rx = monotonictime;
  m_probe_sent = false;
  }

uint16_t OvmsServerV3::NextMsgId()
  {
  // skip id 0:
  if (m_msgid == 0) m_msgid = 1;
  return m_msgid++;
  }

void OvmsServerV3::SetStatus(const char* status, bool fault /*=false*/, State newstate /*=Undefined*/)
  {
  if (fault)
    ESP_LOGE(TAG, "Status: %s", status);
  else
    ESP_LOGI(TAG, "Status: %s", status);
  m_status = status;
  if (newstate != Undefined && newstate != m_state)
    {
    m_state = newstate;
    if (m_state == OvmsServerV3::Connected)
      {
      m_connected_since = monotonictime;
      m_last_rx = m_connected_since;
      m_probe_sent = false;
      }
    else
      {
      m_connected_since = 0;
      m_last_rx = 0;
      m_probe_sent = false;
      }
    switch (m_state)
      {
      case OvmsServerV3::WaitNetwork:
        MyEvents.SignalEvent("server.v3.waitnetwork", (void*)m_status.c_str(), m_status.length()+1);
        break;
      case OvmsServerV3::ConnectWait:
        MyEvents.SignalEvent("server.v3.connectwait", (void*)m_status.c_str(), m_status.length()+1);
        break;
      case OvmsServerV3::Connecting:
        MyEvents.SignalEvent("server.v3.connecting", (void*)m_status.c_str(), m_status.length()+1);
        break;
      case OvmsServerV3::Authenticating:
        MyEvents.SignalEvent("server.v3.authenticating", (void*)m_status.c_str(), m_status.length()+1);
        break;
      case OvmsServerV3::Connected:
        MyEvents.SignalEvent("server.v3.connected", (void*)m_status.c_str(), m_status.length()+1);
        break;
      case OvmsServerV3::Disconnected:
        MyEvents.SignalEvent("server.v3.disconnected", (void*)m_status.c_str(), m_status.length()+1);
        break;
      case OvmsServerV3::WaitReconnect:
        MyEvents.SignalEvent("server.v3.waitreconnect", (void*)m_status.c_str(), m_status.length()+1);
        break;
      default:
        break;
      }
    }
  }

void OvmsServerV3::MetricModified(OvmsMetric* metric)
  {
  if (metric == NULL) return;
  if (!m_updatetime_immediately) return;
  if (!m_mgconn) return;
  if (!StandardMetrics.ms_s_v3_connected->AsBool()) return;

  if (metric->IsDefined() &&
      metric->IsModified(MyOvmsServerV3Modifier) &&
      m_metrics_immediately.CheckFilter(metric->m_name))
    {
    m_have_immediately = true;
    // TransmitMetric() done by OvmsServerV3MongooseCallback(MG_EV_POLL)
    }
  }

bool OvmsServerV3::NotificationFilter(OvmsNotifyType* type, const char* subtype)
  {
  // Filter our own auth failure notifications (queued entries would be sent after fixing the credentials):
  if (subtype && strcmp(subtype, "server.v3.auth.failure") == 0)
    return false;

  // Accept these notifications types:
  if (strcmp(type->m_name, "info") == 0 ||
      strcmp(type->m_name, "error") == 0 ||
      strcmp(type->m_name, "alert") == 0 ||
      strcmp(type->m_name, "data") == 0)
    return true;
  else
    return false;
  }

bool OvmsServerV3::IncomingNotification(OvmsNotifyType* type, OvmsNotifyEntry* entry)
  {
  if (strcmp(type->m_name,"info")==0)
    {
    // Info notifications
    if (!StandardMetrics.ms_s_v3_connected->AsBool() || m_ota_paused)
      {
      m_notify_info_pending = true;
      return false;
      }
    uint16_t txid = TransmitNotificationInfo(entry);
    if (!txid) m_notify_info_pending = true;
    return (txid != 0);
    }
  else if (strcmp(type->m_name,"error")==0)
    {
    // Error notification
    if (!StandardMetrics.ms_s_v3_connected->AsBool() || m_ota_paused)
      {
      m_notify_error_pending = true;
      return false;
      }
    uint16_t txid = TransmitNotificationError(entry);
    if (!txid) m_notify_error_pending = true;
    return (txid != 0);
    }
  else if (strcmp(type->m_name,"alert")==0)
    {
    // Alert notifications
    if (!StandardMetrics.ms_s_v3_connected->AsBool() || m_ota_paused)
      {
      m_notify_alert_pending = true;
      return false;
      }
    uint16_t txid = TransmitNotificationAlert(entry);
    if (!txid) m_notify_alert_pending = true;
    return (txid != 0);
    }
  else if (strcmp(type->m_name,"data")==0)
    {
    // Data notifications
    if (!StandardMetrics.ms_s_v3_connected->AsBool()) return false;
    m_notify_data_pending = true;
    return false; // We just flag it for later transmission
    }
  else
    return true; // Mark it read, as no interest to us
  }

void OvmsServerV3::EventListener(std::string event, void* data)
  {
  int64_t now = StandardMetrics.ms_m_monotonic->AsInt();
  if (event == "ota.flash.starting")
    {
    m_ota_paused = true;
    return;
    }
  if (event == "ota.flash.done" || event == "ota.flash.abort")
    {
    m_ota_paused = false;
    m_last_rx = now;
    m_probe_sent = false;
    return;
    }
  if (event == "config.changed" || event == "config.mounted")
    {
    ConfigChanged((OvmsConfigParam*) data);
    }
  if (event == "location.alert.flatbed.moved" || event == "location.alert.valet.bounds" ||
      event == "vehicle.charge.start" || event == "vehicle.charge.stop" ||
      event == "vehicle.charge.finished" || event == "vehicle.awake" ||
      event == "vehicle.on" || event == "vehicle.off" ||           
      event == "vehicle.locked" || event == "vehicle.unlocked" ||
      event == "app.disconnected")
    {
    if (!StandardMetrics.ms_s_v3_connected->AsBool() || m_ota_paused) return;
    m_lasttx_priority = now;
    m_lasttx = now;
    TransmitModifiedMetrics();
    }
  if (event == "app.connected" || event == "server.v3.connected")
    {
    if (!StandardMetrics.ms_s_v3_connected->AsBool() || m_ota_paused) return;
    
    if ( (now - m_lasttx_sendall) > 30 )
      {
      m_lasttx_sendall = now;
      m_lasttx_priority = now;
      m_lasttx = now;
      TransmitAllMetrics();
      }
    else if ( (now - m_lasttx) > 20 )
      {
      m_lasttx_priority = now;
      m_lasttx = now;
      TransmitModifiedMetrics();
      }
    }
  }

/**
 * ConfigChanged: read new configuration
 *  - param: NULL = read all configurations
 */
void OvmsServerV3::ConfigChanged(OvmsConfigParam* param)
  {
  bool do_reconnect = false;

  // as we're also called from the constructor, ensure exclusive config access:
  auto cfglock = MyConfig.Lock();

  if (param == NULL)
    param = MyConfig.CachedParam("server.v3");

  if (param->GetName() == "server.v3")
    {
    m_updatetime_connected = param->GetValueInt("updatetime.connected", 10);
    m_updatetime_idle = param->GetValueInt("updatetime.idle", 600);
    m_updatetime_on = param->GetValueInt("updatetime.on", 5);
    m_updatetime_awake = param->GetValueInt("updatetime.awake", 60);
    m_updatetime_charging = param->GetValueInt("updatetime.charging", 10);
    m_updatetime_sendall = param->GetValueInt("updatetime.sendall", 1200);
    m_updatetime_keepalive = param->GetValueInt("updatetime.keepalive", 29*60);
    m_updatetime_probe = param->GetValueInt("updatetime.probe", 60);
    if (m_updatetime_probe < 10) m_updatetime_probe = 10;
    m_liveness_enabled = param->GetValueBool("liveness.enabled", false);
    m_legacy_event_topic = param->GetValueBool("events.legacy_topic", true);
    m_retain_depth_limit = param->GetValueBool("retain.depth.limit", false);
    m_updatetime_priority = param->GetValueBool("updatetime.priority", false);
    m_updatetime_immediately = param->GetValueBool("updatetime.immediately", false);
    m_max_per_call_sendall = param->GetValueInt("queue.sendall", 100);
    if (m_max_per_call_sendall < 1) m_max_per_call_sendall = 1;
    m_max_per_call_modified = param->GetValueInt("queue.modified", 150);
    if (m_max_per_call_modified < 1) m_max_per_call_modified = 1;

    m_metrics_filter.LoadFilters(param->GetValue("metrics.include"),
                                param->GetValue("metrics.exclude"));
    m_metrics_priority.LoadFilters(param->GetValue("metrics.priority"),
                                  param->GetValue("metrics.exclude"));
    m_metrics_immediately.LoadFilters(param->GetValue("metrics.include.immediately"),
                                      param->GetValue("metrics.exclude.immediately"));
    // New configurable timings:
    m_conn_stable_wait = param->GetValueInt("conn.stable_wait", 10);
    if (m_conn_stable_wait < 3) m_conn_stable_wait = 3;
    m_conn_jitter_max  = param->GetValueInt("conn.jitter.max", 5);
    if (m_conn_jitter_max < 0) m_conn_jitter_max = 0;

    // Check for changes that need a reconnect:
    if (param->GetValue("server") != m_server ||
        param->GetValue("port") != m_port ||
        param->GetValueBool("tls") != m_tls ||
        param->GetValueBool("mqtt5", false) != m_mqtt5 ||
        param->GetValue("user") != m_user ||
        param->GetValue("clientid") != m_clientid ||
        param->GetValue("topic.prefix") != m_topic_prefix)
      {
      do_reconnect = true;
      }
    }

  else if (param->GetName() == "password")
    {
    // Check for changes that need a reconnect:
    if (param->GetValue("server.v3") != m_password)
      {
      do_reconnect = true;
      }
    }

  if (do_reconnect && (m_mgconn || m_connretry < 0))
    {
    Disconnect();
    if (m_connretry < 0) m_connretry = 2;
    SetStatus("Server/credentials changed, reconnecting...", false, WaitReconnect);
    }
  }

void OvmsServerV3::NetUp(std::string event, void* data)
  {
  // workaround for wifi AP mode startup (manager up before interface)
  if ((m_mgconn == NULL) && MyNetManager.MongooseRunning() && (m_connretry >= 0))
    {
    ESP_LOGI(TAG, "Network is up, so attempt network connection");
    Connect(); // Kick off the connection
    }
  }

void OvmsServerV3::NetDown(std::string event, void* data)
  {
  if (m_mgconn)
    {
    ESP_LOGI(TAG, "Network is down, so disconnect network connection");
    Disconnect();
    }
  }

void OvmsServerV3::NetReconfigured(std::string event, void* data)
  {
  if (m_connretry >= 0)
    {
    ESP_LOGI(TAG, "Network was reconfigured: disconnect, and reconnect in 10 seconds");
    Disconnect();
    m_connretry = 10;
    m_connection_counter = 0;
    }
  }

void OvmsServerV3::NetmanInit(std::string event, void* data)
  {
  if ((m_mgconn == NULL) && (MyNetManager.m_connected_any) && (m_connretry >= 0))
    {
    ESP_LOGI(TAG, "Network is up, so attempt network connection");
    Connect(); // Kick off the connection
    }
  }

void OvmsServerV3::NetmanStop(std::string event, void* data)
  {
  if (m_mgconn)
    {
    ESP_LOGI(TAG, "Network is down, so disconnect network connection");
    Disconnect();
    }
  }

void OvmsServerV3::LivenessCheck()
  {
  if (!m_liveness_enabled || m_ota_paused || !m_mgconn || !StandardMetrics.ms_s_v3_connected->AsBool())
    return;

  int64_t now = StandardMetrics.ms_m_monotonic->AsInt();
  if (m_last_rx == 0)
    {
    m_last_rx = now;
    return;
    }

  const int64_t silence = now - m_last_rx;
  if (silence < m_updatetime_probe)
    {
    m_probe_sent = false;
    return;
    }

  if (!m_probe_sent)
    {
    auto mglock = MongooseLock(pdMS_TO_TICKS(1000));
    if (mglock && m_mgconn)
      {
      ESP_LOGV(TAG, "No inbound MQTT traffic for %llds, sending ping", (long long)silence);
      mg_mqtt_ping(m_mgconn);
      m_probe_sent = true;
      }
    return;
    }

  if (silence >= (m_updatetime_probe + 30))
    {
    ESP_LOGE(TAG, "MQTT liveness timeout after %llds with no inbound traffic, reconnecting",
             (long long)silence);
    Disconnect();
    m_connretry = 30;
    m_connection_counter = 0;
    }
  }

void OvmsServerV3::Ticker1(std::string event, void* data)
  {
  bool net_connected = StdMetrics.ms_m_net_connected->AsBool();
  bool net_ip        = StdMetrics.ms_m_net_ip->AsBool();
  bool net_good_sq   = true;
  if (StdMetrics.ms_m_net_good_sq->IsDefined())
    net_good_sq = StdMetrics.ms_m_net_good_sq->AsBool();

  m_connection_available = (net_connected && net_ip && net_good_sq);

  // Reset jitter & counters when network lost
  if (!m_connection_available)
    {
    if (m_mgconn)
      {
      ESP_LOGW(TAG,"Network lost (connected=%d ip=%d gSQ=%d) → disconnect",
               (int)net_connected,(int)net_ip,(int)net_good_sq);
      Disconnect();
      m_connretry = 10;
      }
    if (m_connection_counter != 0 || m_connect_jitter != -1)
      ESP_LOGD(TAG,"Reset counters (counter=%d jitter=%d)", m_connection_counter, m_connect_jitter);
    m_connection_counter = 0;
    m_connect_jitter = -1;
    }
  else
    {
    // Choose jitter once when network first becomes stable
    if (m_connection_counter == 0 && m_connect_jitter == -1)
      {
      m_connect_jitter = (m_conn_jitter_max > 0) ? (esp_random() % (m_conn_jitter_max+1)) : 0;
      ESP_LOGI(TAG,"Pick jitter=%d (stable_wait=%d)", m_connect_jitter, m_conn_stable_wait);
      }

    if (m_connection_counter < (m_conn_stable_wait + m_connect_jitter))
      {
      m_connection_counter++;
      }
    }

  // Attempt connect only when:
  //  - no retry countdown active & retry not inhibited
  //  - stable period + jitter reached
  // Initial connect countdown
  if (m_connretry == 0 &&
      m_connection_counter >= (m_conn_stable_wait + m_connect_jitter) &&
      !StandardMetrics.ms_s_v3_connected->AsBool() &&
      m_mgconn == NULL)
    {
    ESP_LOGI(TAG,"Attempt connect: counter=%d need=%d jitter=%d",
              m_connection_counter, m_conn_stable_wait + m_connect_jitter, m_connect_jitter);
    Connect();
    return;
    }

  // Retry backoff countdown
  if (m_connretry > 0)
    {
    m_connretry--;
    ESP_LOGD(TAG, "Retry countdown: %d (counter=%d jitter=%d stable_wait=%d)",
             m_connretry, m_connection_counter, m_connect_jitter, m_conn_stable_wait);
    if (m_connretry == 0 &&
        m_connection_counter >= (m_conn_stable_wait + (m_connect_jitter<0?0:m_connect_jitter)))
      {
      if (m_mgconn) Disconnect();
      ESP_LOGI(TAG, "Retry timer elapsed -> reconnect (counter=%d jitter=%d)",
               m_connection_counter, m_connect_jitter);
      // If desired, pick a new jitter value for retries:
      if (m_conn_jitter_max > 0 && m_connect_jitter >= 0)
        {
        m_connect_jitter = esp_random() % (m_conn_jitter_max + 1);
        ESP_LOGD(TAG, "Re-pick jitter for retry: %d", m_connect_jitter);
        }
      Connect();
      return;
      }
    }

  if (StandardMetrics.ms_s_v3_connected->AsBool())
    {
    if (m_ota_paused)
      return;
    LivenessCheck();
    bool carawake = StandardMetrics.ms_v_env_awake->AsBool();
    bool caron = StandardMetrics.ms_v_env_on->AsBool();
    bool carcharging = StandardMetrics.ms_v_charge_inprogress->AsBool();
    int64_t now = StandardMetrics.ms_m_monotonic->AsInt();
    int next = m_updatetime_idle;
    if (caron)
      next = m_updatetime_on;
    else if (carcharging)
      next = m_updatetime_charging;
    else if (m_peers > 0)
      next = m_updatetime_connected;
    else if (carawake)
      next = m_updatetime_awake;

    if (m_sendall)
      {
      auto mglock = MongooseLock();
      ESP_LOGI(TAG, "Subscribe to MQTT topics");
      struct mg_mqtt_opts sub_opts;
      for (size_t k = 0; k < m_conn_topics.size(); k++)
        {
        memset(&sub_opts, 0, sizeof(sub_opts));
        sub_opts.topic = mg_str(m_conn_topics[k].c_str());
        sub_opts.qos = 1;
        mg_mqtt_sub(m_mgconn, &sub_opts);
        }

      ESP_LOGI(TAG, "Transmit all metrics");
      m_lasttx_sendall = now;
      m_lasttx_priority = now;
      m_lasttx = now;
      m_sendall = false;
      TransmitAllMetrics();
      }

    if (m_notify_info_pending)  TransmitPendingNotificationsInfo();
    if (m_notify_error_pending) TransmitPendingNotificationsError();
    if (m_notify_alert_pending) TransmitPendingNotificationsAlert();
    if (m_notify_data_pending && m_notify_data_waitcomp==0)
      TransmitPendingNotificationsData();

    TransmitEvents();
#ifdef CONFIG_OVMS_SC_JAVASCRIPT_DUKTAPE
    CheckDuktapeJobsCompleted();
#endif

    if ((m_lasttx_sendall == 0) || (now > (m_lasttx_sendall + m_updatetime_sendall)))
      {
      //ESP_LOGI(TAG, "Transmit all metrics");
      m_lasttx_sendall = now;
      m_lasttx_priority = now;
      m_lasttx = now;
      TransmitAllMetrics();
      }
    else if ((m_lasttx_priority==0) || (m_updatetime_priority && carawake && (now > (m_lasttx_priority + m_updatetime_on))))
      {
      //ESP_LOGI(TAG, "Transmit priority metrics");
      m_lasttx_priority = now;
      TransmitPriorityMetrics();
      }
    else if ((m_lasttx==0) || (now > (m_lasttx + next)))
      {
      //ESP_LOGI(TAG, "Transmit modified metrics");
      m_lasttx = now;
      TransmitModifiedMetrics();
      }
    }
  }

void OvmsServerV3::RequestUpdate(const char* requested)
  {
  if (requested == NULL) return;
  if (strcmp(requested, "all") == 0)
    {
    m_lasttx_sendall = 0;
    }
  else if (strcmp(requested, "priority") == 0)
    {
    m_lasttx_priority = 0;
    }
  else if (strcmp(requested, "modified") == 0)
    {
    m_lasttx = 0;
    }
  }

void OvmsServerV3::Ticker60(std::string event, void* data)
  {
  CountClients();
  }

void OvmsServerV3::SetPowerMode(PowerMode powermode)
  {
  m_powermode = powermode;
  switch (powermode)
    {
    case On:
      break;
    case Sleep:
      break;
    case DeepSleep:
      break;
    case Off:
      break;
    default:
      break;
    }
  }

void ovmsv3_start(int verbosity, OvmsWriter* writer, OvmsCommand* cmd, int argc, const char* const* argv)
  {
  if (MyOvmsServerV3 == NULL)
    {
    writer->puts("Launching OVMS Server V3 connection (oscv3)");
    MyOvmsServerV3 = new OvmsServerV3("oscv3");
    }
  else
    {
    writer->puts("OVMS v3 server has already been started");
    }
  }

void ovmsv3_stop(int verbosity, OvmsWriter* writer, OvmsCommand* cmd, int argc, const char* const* argv)
  {
  if (MyOvmsServerV3 != NULL)
    {
    writer->puts("Stopping OVMS Server V3 connection (oscv3)");
    OvmsServerV3 *instance = MyOvmsServerV3;
    MyOvmsServerV3 = NULL;
    delete instance;
    }
  else
    {
    writer->puts("OVMS v3 server has not been started");
    }
  }

void ovmsv3_status(int verbosity, OvmsWriter* writer, OvmsCommand* cmd, int argc, const char* const* argv)
  {
  if (MyOvmsServerV3 == NULL)
    {
    writer->puts("OVMS v3 server has not been started");
    }
  else
    {
    switch (MyOvmsServerV3->m_state)
      {
      case OvmsServerV3::WaitNetwork:
        writer->puts("State: Waiting for network connectivity");
        break;
      case OvmsServerV3::ConnectWait:
        writer->printf("State: Waiting to connect (%d second(s) remaining)\n",MyOvmsServerV3->m_connretry);
        break;
      case OvmsServerV3::Connecting:
        writer->puts("State: Connecting...");
        break;
      case OvmsServerV3::Authenticating:
        writer->puts("State: Authenticating...");
        break;
      case OvmsServerV3::Connected:
        writer->puts("State: Connected");
        break;
      case OvmsServerV3::Disconnected:
        writer->puts("State: Disconnected");
        break;
      case OvmsServerV3::WaitReconnect:
        writer->printf("State: Waiting to reconnect (%d second(s) remaining)\n",MyOvmsServerV3->m_connretry);
        break;
      default:
        writer->puts("State: undetermined");
        break;
      }
    writer->printf("       %s\n",MyOvmsServerV3->m_status.c_str());
    if (MyOvmsServerV3->m_connected_since > 0)
      {
      writer->printf("       Connected since: %llds ago\n",
                     (long long)(monotonictime - MyOvmsServerV3->m_connected_since));
      }
    if (MyOvmsServerV3->m_last_rx > 0)
      {
      writer->printf("       Last RX: %llds ago\n",
                     (long long)(monotonictime - MyOvmsServerV3->m_last_rx));
      }
    }
  }

void ovmsv3_update(int verbosity, OvmsWriter* writer, OvmsCommand* cmd, int argc, const char* const* argv)
  {
  if (MyOvmsServerV3 == NULL)
    {
    writer->puts("ERROR: OVMS v3 server has not been started");
    }
  else
    {
    const char* cname = cmd->GetName();
    const char* requested = "modified";

    if (strcmp(cname, "all") == 0)
      {
      requested = "all";
      }
    else if (strcmp(cname, "priority") == 0)
      {
      requested = "priority";
      }

    MyOvmsServerV3->RequestUpdate(requested);
    writer->printf("Server V3 data update for %s metrics has been scheduled\n", requested);
    }
  }

// Process metric request (payload: include patterns; use IdFilter)
void OvmsServerV3::ProcessClientMetricRequest(const std::string& clientid, const std::string& payload)
{
  if (payload.empty()) return;

  // Build a temporary include-only filter from the payload (supports *, prefix*)
  IdFilter reqfilter(TAG);
  reqfilter.LoadFilters(payload); // include only

  for (OvmsMetric* m = MyMetrics.m_first; m; m = m->m_next)
  {
  const std::string name(m->m_name);
  if (!reqfilter.CheckFilter(name))
    continue;
  if (m->IsDefined())
    TransmitMetric(m);
  }
}

// Process config request (payload: param/instance)
void OvmsServerV3::ProcessClientConfigRequest(const std::string& clientid, const std::string& payload)
  {
  if (payload.empty()) return;
  std::string req = payload;
  auto trim=[&](std::string& s){
    size_t a=s.find_first_not_of(" \t\r\n");
    size_t b=s.find_last_not_of(" \t\r\n");
    if (a==std::string::npos){ s.clear(); return; }
    s=s.substr(a,b-a+1);
  };
  trim(req);
  size_t sep=req.find('/');
  if (sep==std::string::npos) return;
  std::string param=req.substr(0,sep);
  std::string inst =req.substr(sep+1);
  if (param.empty()||inst.empty()) return;

  std::string value = MyConfig.GetParamValue(param.c_str(), inst.c_str());

  auto mglock = MongooseLock();
  if (!m_mgconn) return;

  std::string topic(m_topic_prefix);
  topic.append("client/").append(clientid).append("/config/");
  topic.append(mqtt_topic(param)).append("/").append(mqtt_topic(inst));

  struct mg_mqtt_opts pub_opts;
  memset(&pub_opts, 0, sizeof(pub_opts));
  struct mg_mqtt_prop alias_prop;
  int alias = ApplyTopicAlias(topic, &pub_opts, &alias_prop);
  pub_opts.topic = (alias == 2) ? mg_str("") : mg_str(topic.c_str());
  pub_opts.message = mg_str(value.c_str());
  pub_opts.qos = 0;
  pub_opts.retain = false;
  mg_mqtt_pub(m_mgconn, &pub_opts);
  ESP_LOGD(TAG,"Tx config %s=%s", topic.c_str(), value.c_str());
  }

OvmsServerV3Init MyOvmsServerV3Init  __attribute__ ((init_priority (6200)));

OvmsServerV3Init::OvmsServerV3Init()
  {
  ESP_LOGI(TAG, "Initialising OVMS V3 Server (6200)");

  OvmsCommand* cmd_server = MyCommandApp.FindCommand("server");
  OvmsCommand* cmd_v3 = cmd_server->RegisterCommand("v3","OVMS Server V3 Protocol", ovmsv3_status, "", 0, 0, false);
  cmd_v3->RegisterCommand("start","Start an OVMS V3 Server Connection",ovmsv3_start);
  cmd_v3->RegisterCommand("stop","Stop an OVMS V3 Server Connection",ovmsv3_stop);
  cmd_v3->RegisterCommand("status","Show OVMS V3 Server connection status",ovmsv3_status);

  OvmsCommand* cmd_update = cmd_v3->RegisterCommand("update", "Request OVMS V3 Server data update", ovmsv3_update);
  cmd_update->RegisterCommand("all", "Transmit all metrics", ovmsv3_update);
  cmd_update->RegisterCommand("modified", "Transmit modified metrics only", ovmsv3_update);
  cmd_update->RegisterCommand("priority", "Transmit priority metrics only", ovmsv3_update);

  using std::placeholders::_1;
  using std::placeholders::_2;
  MyEvents.RegisterEvent(TAG, "*", std::bind(&OvmsServerV3Init::EventListenerInit, this, _1, _2));

  MyConfig.RegisterParam("server.v3", "V3 Server Configuration", true, true);
  // Our instances:
  //   'server': The server name/ip
  //   'user': The server username
  //   'port': The port to connect to (default: 1883)
  //   'mqtt5': Connect using MQTT 5 instead of MQTT 3.1.1 (default: no);
  //            enables uplink topic aliasing as offered by the broker
  // Also note:
  //  Parameter "vehicle", instance "id", is the vehicle ID
  //  Parameter "password", instance "server.v3", is the server password
  }

void OvmsServerV3Init::AutoInit()
  {
  if (MyConfig.GetParamValueBool("auto", "server.v3", false))
    MyOvmsServerV3 = new OvmsServerV3("oscv3");
  }
  
void OvmsServerV3Init::EventListenerInit(std::string event, void* data)
  {
  if (event.compare(0,7,"ticker.") == 0) return; // Skip ticker.* events
  if (event.compare(0,6,"clock.") == 0) return; // Skip clock.* events
  if (event.compare("system.event") == 0) return; // Skip event
  if (event.compare("system.wifi.scan.done") == 0) return; // Skip event

  if (MyOvmsServerV3)
    {
    MyOvmsServerV3->IncomingEvent(event, data);
    }
  }
  
