/*
;    Project:       Open Vehicle Monitor System
;    Date:          4th December 2026
;
;    Changes:
;    1.0  Initial release
;
;    (C) 2026       Michael Geddes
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
;
; QEMU OpenCores Ethernet (openeth) network interface
;
; ESP-IDF provides an OpenCores Ethernet MAC driver for the sole purpose of
; running an application in the Espressif QEMU fork (the esp32 machine has no
; WiFi MAC emulation). This brings that interface up as the module's network
; connection when running under QEMU, so the networking code paths -- server
; v3 / MQTT, webserver, network manager state -- can be exercised in
; emulation. It is only compiled when CONFIG_OVMS_QEMU_OPENETH is set
; ("Emulation Support" in menuconfig, default off; useful for running the
; module under QEMU) and does nothing otherwise.
*/

#include "ovms_log.h"
static const char *TAG = "qemu-eth";

#ifdef CONFIG_OVMS_QEMU_OPENETH

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "lwip/inet.h"
#include "esp_eth.h"
#include "esp_eth_mac_openeth.h"
#include "esp_mac.h"

#include "ovms.h"
#include "ovms_metrics.h"
#include "metrics_standard.h"
#include "ovms_events.h"
#include "ovms_netmanager.h"

static esp_netif_t *s_qemu_eth_netif = NULL;
static bool s_qemu_eth_indicated = false;
static bool s_qemu_eth_static = false;

static void qemu_eth_apply_static(void)
  {
  // QEMU user-mode networking (slirp) uses a fixed, deterministic addressing
  // scheme, so configure it statically: more reliable under emulation than
  // DHCP (the openeth emulation has been observed to complete the DHCP
  // exchange on the wire while the esp_netif client never accepts the result,
  // and no IP event or interface address ever appears).
  esp_netif_t *netif = s_qemu_eth_netif;
  if (netif == NULL)
    return;
  esp_netif_dhcpc_stop(netif);
  esp_netif_ip_info_t ip;
  memset(&ip, 0, sizeof(ip));
  ip.ip.addr = ipaddr_addr("10.0.2.15");
  ip.gw.addr = ipaddr_addr("10.0.2.2");
  ip.netmask.addr = ipaddr_addr("255.255.255.0");
  esp_err_t err = esp_netif_set_ip_info(netif, &ip);
  esp_netif_dns_info_t dns;
  memset(&dns, 0, sizeof(dns));
  dns.ip.type = ESP_IPADDR_TYPE_V4;
  dns.ip.u_addr.ip4.addr = ipaddr_addr("10.0.2.3");
  esp_netif_set_dns_info(netif, ESP_NETIF_DNS_MAIN, &dns);
  ESP_LOGI(TAG, "QEMU openeth: static slirp config 10.0.2.15/24 gw 10.0.2.2"
           " (esp_netif_set_ip_info rc=0x%x)", (unsigned) err);
  }

static void qemu_eth_indicate(const esp_ip4_addr_t *ip)
  {
  if (s_qemu_eth_indicated)
    return;
  s_qemu_eth_indicated = true;

  char ipstr[IP4ADDR_STRLEN_MAX];
  esp_ip4addr_ntoa(ip, ipstr, sizeof(ipstr));
  ESP_LOGI(TAG, "QEMU openeth: acquired IP %s", ipstr);

  // Mirror the state the wifi/modem paths establish (see
  // OvmsNetManager::WifiConnect and OvmsNetManager::DoSafePrioritiseAndIndicate)
  // so the network services -- esp. server v3 -- see a usable connection.
  // m_network_any is the gate for OvmsNetManager::StartMongooseTask(), which
  // in turn signals "network.mgr.init" (telnet / web server listeners) and
  // provides the Mongoose runtime the server v3 connection runs on.
  // Record the link in m_connected_eth as well: the aggregate connectivity is
  // recomputed from the wifi/modem flags whenever they change (the modem
  // powers off during auto init), which would otherwise retract this
  // connection and stop the Mongoose task again.
  MyNetManager.m_connected_eth = true;
  MyNetManager.m_connected_any = true;
  MyNetManager.m_network_any = true;
  StdMetrics.ms_m_net_connected->SetValue(true);
  StdMetrics.ms_m_net_ip->SetValue(std::string(ipstr));
#ifdef CONFIG_OVMS_SC_GPL_MONGOOSE
  MyNetManager.StartMongooseTask();
#endif // CONFIG_OVMS_SC_GPL_MONGOOSE
  MyEvents.SignalEvent("network.up", NULL);
  MyEvents.SignalEvent("network.interface.change", NULL);
  }

static void qemu_eth_event(void *arg, esp_event_base_t event_base,
                            int32_t event_id, void *event_data)
  {
  if (event_id == ETHERNET_EVENT_START)
    ESP_LOGI(TAG, "QEMU openeth: driver started");
  else if (event_id == ETHERNET_EVENT_CONNECTED)
    {
    ESP_LOGI(TAG, "QEMU openeth: link up");
    if (!s_qemu_eth_static)
      {
      s_qemu_eth_static = true;
      qemu_eth_apply_static();
      }
    }
  else if (event_id == ETHERNET_EVENT_DISCONNECTED)
    ESP_LOGI(TAG, "QEMU openeth: link down");
  }

static void qemu_eth_ip_event(void *arg, esp_event_base_t event_base,
                               int32_t event_id, void *event_data)
  {
  if (event_id != IP_EVENT_ETH_GOT_IP)
    {
    // Diagnostic: log whichever IP events this netif produces
    ESP_LOGI(TAG, "QEMU openeth: IP_EVENT id %d", (int) event_id);
    return;
    }
  ip_event_got_ip_t *evt = (ip_event_got_ip_t *) event_data;
  qemu_eth_indicate(&evt->ip_info.ip);
  }

static void qemu_eth_watch_task(void *pv)
  {
  // Fallback for emulated environments: watch the interface address. Under
  // QEMU the DHCP exchange completes on the wire but the esp_netif IP event
  // has been observed not to be delivered, so poll for the assigned address.
  for (;;)
    {
    vTaskDelay(pdMS_TO_TICKS(1000));
    if (s_qemu_eth_netif == NULL)
      continue;
    esp_netif_ip_info_t ip;
    if ((esp_netif_get_ip_info(s_qemu_eth_netif, &ip) == ESP_OK)
        && (ip.ip.addr != 0))
      {
      qemu_eth_indicate(&ip.ip);
      }
    }
  }

extern "C" void qemu_eth_start(void)
  {
  ESP_LOGI(TAG, "Starting QEMU OpenCores Ethernet interface (openeth)");

  esp_netif_inherent_config_t base_cfg = ESP_NETIF_INHERENT_DEFAULT_ETH();
  base_cfg.route_prio = 64;
  esp_netif_config_t netif_cfg =
    {
    .base = &base_cfg,
    .driver = NULL,
    .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH
    };
  esp_netif_t *netif = esp_netif_new(&netif_cfg);
  if (netif == NULL)
    {
    ESP_LOGE(TAG, "esp_netif_new failed");
    return;
    }
  s_qemu_eth_netif = netif;

  eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
  esp_eth_mac_t *mac = esp_eth_mac_new_openeth(&mac_config);
  eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
  phy_config.autonego_timeout_ms = 100;
  esp_eth_phy_t *phy = esp_eth_phy_new_dp83848(&phy_config);
  if ((mac == NULL) || (phy == NULL))
    {
    ESP_LOGE(TAG, "openeth MAC/PHY initialisation failed");
    return;
    }

  esp_eth_config_t eth_config = ETH_DEFAULT_CONFIG(mac, phy);
  esp_eth_handle_t eth_handle = NULL;
  if (esp_eth_driver_install(&eth_config, &eth_handle) != ESP_OK)
    {
    ESP_LOGE(TAG, "esp_eth_driver_install failed");
    return;
    }

  // The emulated MAC has no factory address; log what the eFuse derived and
  // use a fixed, locally administered unicast address (deterministic and
  // independent of the eFuse emulation):
  uint8_t efuse_mac[6];
  esp_read_mac(efuse_mac, ESP_MAC_ETH);
  uint8_t eth_mac_addr[6] = { 0x02, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e };
  ESP_LOGI(TAG, "QEMU openeth: eFuse ETH MAC %02x:%02x:%02x:%02x:%02x:%02x,"
           " using fixed MAC %02x:%02x:%02x:%02x:%02x:%02x",
           efuse_mac[0], efuse_mac[1], efuse_mac[2],
           efuse_mac[3], efuse_mac[4], efuse_mac[5],
           eth_mac_addr[0], eth_mac_addr[1], eth_mac_addr[2],
           eth_mac_addr[3], eth_mac_addr[4], eth_mac_addr[5]);
  ESP_ERROR_CHECK(esp_eth_ioctl(eth_handle, ETH_CMD_S_MAC_ADDR, eth_mac_addr));

  esp_eth_netif_glue_handle_t glue = esp_eth_new_netif_glue(eth_handle);
  ESP_ERROR_CHECK(esp_netif_attach(netif, glue));

  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID,
    qemu_eth_ip_event, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID,
    qemu_eth_event, NULL));

  // Frames are received by the openeth driver's own interrupt-driven RX task
  // and handed to lwIP by esp_eth_netif_glue. Do not add a second consumer:
  // polling mac->receive() here races that task for descriptors, and lwIP
  // takes ownership of the buffer (eth_l2_free() -> free()), so a shim must
  // also never pass a static or reused buffer.
  ESP_ERROR_CHECK(esp_eth_start(eth_handle));

  xTaskCreatePinnedToCore(qemu_eth_watch_task, "OVMS QEMU ETH", 2048, NULL, 3,
    NULL, CORE(0));
  }

#else /* CONFIG_OVMS_QEMU_OPENETH */

extern "C" void qemu_eth_start(void)
  {
  }

#endif /* CONFIG_OVMS_QEMU_OPENETH */
