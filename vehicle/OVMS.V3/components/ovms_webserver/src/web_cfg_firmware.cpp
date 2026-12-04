/*
;    Project:       Open Vehicle Monitor System
;    Date:          November 2025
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

#include <dirent.h>
#include "ovms_webserver.h"
#include "ovms_version.h"

#define _attr(text) (c.encode_html(text).c_str())
#define _html(text) (c.encode_html(text).c_str())

#ifdef CONFIG_OVMS_COMP_OTA
#include "ovms_ota.h"
#include "ovms_utils.h"
#include "esp_log.h"

static const char *TAG = "webserver-ota";

/**
 * HandleCfgFirmware: OTA firmware update & boot setup (URL /cfg/firmware)
 */
void OvmsWebServer::HandleCfgFirmware(PageEntry_t& p, PageContext_t& c)
{
  auto lock = MyConfig.Lock();
  std::string cmdres, mru;
  std::string action;
  ota_info info;
  bool auto_enable, auto_allow_modem;
  std::string auto_hour, server, tag, hardware;
  std::string output;
  std::string version;
  const char *what;
  char buf[132];

  // Background update-check (AJAX): the slow part of this page is the OTA
  // "available version" lookup, which makes a blocking HTTP request to the
  // update server. The page is rendered without it (GetStatus check_update=false)
  // and the browser fetches the result here asynchronously. Returns JSON:
  //   { "version": "<server version>", "update": <bool>, "changelog": "<text>" }
  if (c.getvar("action") == "updatecheck") {
    MyOTA.GetStatus(info, true);    // performs the blocking server version check
    c.head(200,
      "Content-Type: application/json; charset=utf-8\r\n"
      "Cache-Control: no-cache");
    c.printf("{\"version\":\"%s\",\"update\":%s,\"changelog\":\"%s\"}",
      json_encode(info.version_server).c_str(),
      info.update_available ? "true" : "false",
      json_encode(info.changelog_server).c_str());
    c.done();
    return;
  }

  if (c.getvar("action") == "abort") {
    MyOTA.m_abort_flash = true;
    c.head(200,
      "Content-Type: text/plain; charset=utf-8\r\n"
      "Cache-Control: no-cache");
    c.print("Aborting OTA flash operation...\n");
    c.done();
    return;
  }

  if (c.method == "POST") {
    // process form submission:
    bool error = false, showform = true, reboot = false;
    action = c.getvar("action");

    auto_enable = (c.getvar("auto_enable") == "yes");
    auto_allow_modem = (c.getvar("auto_allow_modem") == "yes");
    auto_hour = c.getvar("auto_hour");
    server = c.getvar("server");
    tag = c.getvar("tag");
    hardware = GetOVMSProduct();

    if (action.substr(0,3) == "set") {
      info.partition_boot = c.getvar("boot_old");
      std::string partition_boot = c.getvar("boot");
      if (partition_boot != info.partition_boot) {
        cmdres = ExecuteCommand("ota boot " + partition_boot);
        if (cmdres.find("Error:") != std::string::npos)
          error = true;
        output += "<p><samp>" + cmdres + "</samp></p>";
      }
      else {
        output += "<p>Boot partition unchanged.</p>";
      }

      if (!error) {
        MyConfig.SetParamValueBool("auto", "ota", auto_enable);
        MyConfig.SetParamValueBool("ota", "auto.allow.modem", auto_allow_modem);
        MyConfig.SetParamValue("ota", "auto.hour", auto_hour);
        MyConfig.SetParamValue("ota", "server", server);
        MyConfig.SetParamValue("ota", "tag", tag);
      }

      if (!error && action == "set-reboot")
        reboot = true;
    }
    else if (action == "reboot") {
      reboot = true;
    }
    else {
      error = true;
      output = "<p>Unknown action.</p>";
    }

    // output result:
    if (error) {
      output = "<p class=\"lead\">Error!</p>" + output;
      c.head(400);
      c.alert("danger", output.c_str());
    }
    else {
      c.head(200);
      output = "<p class=\"lead\">OK!</p>" + output;
      c.alert("success", output.c_str());
      if (reboot)
        OutputReboot(p, c);
      if (reboot || !showform) {
        c.done();
        return;
      }
    }
  }
  else {
    // read config:
    auto_enable = MyConfig.GetParamValueBool("auto", "ota", true);
    auto_allow_modem = MyConfig.GetParamValueBool("ota", "auto.allow.modem", false);
    auto_hour = MyConfig.GetParamValue("ota", "auto.hour", "2");
    server = MyConfig.GetParamValue("ota", "server");
    tag = MyConfig.GetParamValue("ota", "tag");
    hardware = GetOVMSProduct();
    // generate form:
    c.head(200);
  }

  // read status:
  // Skip the server "available version" check here (it does a blocking HTTP
  // request); the page fetches it in the background via ?action=updatecheck.
  MyOTA.GetStatus(info, false);
  bool has_factory = ovms_partition_table_has_factory();
  std::string ota_server = MyConfig.GetParamValue("ota", "server", "api.openvehicles.com/firmware/ota");

  c.panel_start("primary", "Firmware setup &amp; update");

  // Wrap the status rows in a form-horizontal so their labels are right-aligned
  // and vertically aligned with their values, matching the tabbed sections below
  // (Bootstrap only styles .control-label that way inside .form-horizontal):
  c.print("<div class=\"form-horizontal\">");
  c.input_info("Firmware version", info.version_firmware.c_str());
  // The server version is filled in asynchronously (see updatecheck script below):
  output = "<span id=\"ota-server-version\" class=\"text-muted\">checking for updates&hellip;</span>";
  output.append(" <button type=\"button\" class=\"btn btn-default\" data-toggle=\"modal\" data-target=\"#version-dialog\" id=\"ota-versioninfo-btn\" disabled>Version info</button>"
                " <button type=\"button\" class=\"btn btn-default action-update-now\">Update now</button>");
  // Emit the "…available" row directly (not via input_info) so its label can take
  // extra top padding: this row's value has buttons (taller than text) that push
  // the version number down to mid-row, so the label is dropped to line up with it.
  c.print("<div class=\"form-group\">"
            "<label class=\"control-label col-sm-3\" style=\"padding-top:12px\">…available:</label>"
            "<div class=\"col-sm-9\"><div class=\"form-control-static\">");
  c.print(output);
  c.print("</div></div></div>");
  c.print("</div>");

  c.print(
    "<ul class=\"nav nav-tabs\">"
      "<li class=\"active\"><a data-toggle=\"tab\" href=\"#tab-setup\">Setup</a></li>"
      "<li><a data-toggle=\"tab\" href=\"#tab-flash-http\">Flash <span class=\"hidden-xs\">from</span> web</a></li>"
      "<li><a data-toggle=\"tab\" href=\"#tab-flash-vfs\">Flash <span class=\"hidden-xs\">from</span> file</a></li>"
    "</ul>"
    "<div class=\"tab-content\">"
      "<div id=\"tab-setup\" class=\"tab-pane fade in active section-setup\">");

  c.form_start(p.uri);

  // Boot partition:
  c.input_info("Running partition", info.partition_running.c_str());
  c.printf("<input type=\"hidden\" name=\"boot_old\" value=\"%s\">", _attr(info.partition_boot));
  c.input_select_start("Boot from", "boot");
  if (has_factory) {
    what = "Factory image";
    version = GetOVMSPartitionVersion(ESP_PARTITION_SUBTYPE_APP_FACTORY);
    if (version != "") {
      snprintf(buf, sizeof(buf), "%s (%s)", what, version.c_str());
      what = buf;
    }
    c.input_select_option(what, "factory", (info.partition_boot == "factory"));
  }
  what = "OTA_0 image";
  version = GetOVMSPartitionVersion(ESP_PARTITION_SUBTYPE_APP_OTA_0);
  if (version != "") {
    snprintf(buf, sizeof(buf), "%s (%s)", what, version.c_str());
    what = buf;
  }
  c.input_select_option(what, "ota_0", (info.partition_boot == "ota_0"));
  what = "OTA_1 image";
  version = GetOVMSPartitionVersion(ESP_PARTITION_SUBTYPE_APP_OTA_1);
  if (version != "") {
    snprintf(buf, sizeof(buf), "%s (%s)", what, version.c_str());
    what = buf;
  }
  c.input_select_option(what, "ota_1", (info.partition_boot == "ota_1"));
  c.input_select_end();

  // Server & auto update:
  c.print("<hr>");
  c.input_checkbox("Enable auto update", "auto_enable", auto_enable,
    "<p>Strongly recommended: if enabled, the module will perform automatic firmware updates within the hour of day specified.</p>");
  c.input("number", "Auto update hour of day", "auto_hour", auto_hour.c_str(), "0-23, default: 2", NULL, "min=\"0\" max=\"23\" step=\"1\"");
  c.input_checkbox("…allow via modem", "auto_allow_modem", auto_allow_modem,
    "<p>Automatic updates are normally only done if a wifi connection is available at the time. Before allowing updates via modem, be aware a single firmware image has a size of 4-5 MB, which may lead to additional costs on your data plan.</p>");
  c.print(
    "<datalist id=\"server-list\">"
      "<option value=\"https://api.openvehicles.com/firmware/ota\">"
      "<option value=\"https://ovms.dexters-web.de/firmware/ota\">"
    "</datalist>"
    "<datalist id=\"tag-list\">"
      "<option value=\"main\">"
      "<option value=\"eap\">"
      "<option value=\"edge\">"
    "</datalist>"
    );
  c.input_text("Update server", "server", server.c_str(), "Specify or select from list (clear to see all options)",
    "<p>Default is <code>https://api.openvehicles.com/firmware/ota</code>.</p>",
    "list=\"server-list\"");
  c.input_text("Version tag", "tag", tag.c_str(), "Specify or select from list (clear to see all options)",
    "<p>Default is <code>main</code> for standard user releases. Use <code>eap</code> (early access program) for "
    "stable (beta test) developer builds, or <code>edge</code> for bleeding edge developer builds. "
    "→<a target=\"_blank\" href=\"https://docs.openvehicles.com/en/latest/userguide/ota.html\">User Guide</a></p>"
    "<div class=\"alert alert-warning\"><b class=\"text-danger\">⚠</b> "
    "<b>Developer builds are meant for development and testing, not for regular daily use!</b> "
    "Developer versions may contain potentially harmful bugs and experiments. When running a developer version, it’s required you "
    "closely follow discussions on the newly developed features, help in testing them by providing feedback, and <b>closely watch "
    "your device and vehicle for any unusual behaviour.</b></div>",
    "list=\"tag-list\"");
  c.input_info("Hardware version", hardware.c_str());

  c.print(
    "<hr>"
    "<div class=\"form-group\">"
      "<div class=\"col-sm-offset-3 col-sm-9\">"
        "<button type=\"submit\" class=\"btn btn-default\" name=\"action\" value=\"set\">Set</button> "
        "<button type=\"submit\" class=\"btn btn-default\" name=\"action\" value=\"set-reboot\">Set &amp; reboot</button> "
        "<button type=\"submit\" class=\"btn btn-default\" name=\"action\" value=\"reboot\">Reboot</button> "
      "</div>"
    "</div>");
  c.form_end();

  c.print(
      "</div>"
      "<div id=\"tab-flash-http\" class=\"tab-pane fade section-flash\">");

  // warn about modem / no internet connection (filled in & kept up to date
  // from m.net.type by the netCheck script below):
  c.print("<div class=\"receiver\" id=\"flash-net-alert\"></div>");

  c.form_start(p.uri);

  // Flash HTTP:
  mru = MyConfig.GetParamValue("ota", "http.mru");
  c.input_text("HTTP URL", "flash_http", mru.c_str(),
    "optional: URL of firmware file",
    "<p>Leave empty to download the latest firmware from the update server. "
    "Note: currently only http is supported.</p>", "list=\"urls\"");

  c.print("<datalist id=\"urls\">");
  if (mru != "")
    c.printf("<option value=\"%s\">", c.encode_html(mru).c_str());
  c.print("</datalist>");

  c.input_button("primary", "Flash now", "action", "flash-http");
  c.form_end();

  c.print(
      "</div>"
      "<div id=\"tab-flash-vfs\" class=\"tab-pane fade section-flash\">");

  c.form_start(p.uri);

  // Flash VFS:
  mru = MyConfig.GetParamValue("ota", "vfs.mru");
  c.input_info("Auto flash",
    // Left-align the list markers with the column's other text (drop the default
    // ~40px <ol> indent) instead of indenting them off to the right:
    "<ol style=\"padding-left:0; list-style-position:inside\">"
      "<li>Place the file <code>ovms3.bin</code> in the SD root directory.</li>"
      "<li>Insert the SD card, wait until the module reboots.</li>"
      "<li>Note: after processing the file will be renamed to <code>ovms3.done</code>.</li>"
    "</ol>");
  // Upload & flash directly (streamed to the OTA partition, no SD card needed).
  // Mirrors the "File path" control below: an input-group for the file picker
  // plus a standard offset button row (as input_button() emits) for the action.
  c.print(
    "<div class=\"form-group\">\n"
      "<label class=\"control-label col-sm-3\" for=\"input-flash_upload_name\">Upload &amp; flash:</label>\n"
      "<div class=\"col-sm-9\">\n"
        "<div class=\"input-group\">\n"
          "<input type=\"text\" class=\"form-control\" id=\"input-flash_upload_name\" placeholder=\"No file selected\" readonly>\n"
          "<div class=\"input-group-btn\">\n"
            "<button type=\"button\" class=\"btn btn-default\" id=\"fw-choose-btn\">Browse&hellip;</button>\n"
          "</div>\n"
        "</div>\n"
        "<input type=\"file\" id=\"input-flash_upload\" accept=\".bin\" style=\"display: none\">\n"
        "<span class=\"help-block\">\n"
          "<p>Select a firmware <code>ovms3.bin</code> from this device and flash it directly to the "
          "module &ndash; no SD card needed. Do not interrupt the upload.</p>\n"
        "</span>\n"
      "</div>\n"
    "</div>\n"
    "<div class=\"form-group\">\n"
      "<div class=\"col-sm-offset-3 col-sm-9\">\n"
        "<button type=\"button\" class=\"btn btn-default\" id=\"fw-upload-btn\">Upload &amp; flash now</button>\n"
      "</div>\n"
    "</div>\n"
    "<hr>");

  c.printf(
    "<div class=\"form-group\">\n"
      "<label class=\"control-label col-sm-3\" for=\"input-flash_vfs\">File path:</label>\n"
      "<div class=\"col-sm-9\">\n"
        "<div class=\"input-group\">\n"
          "<input type=\"text\" class=\"form-control\" placeholder=\"Path to firmware file\" name=\"flash_vfs\" id=\"input-flash_vfs\" value=\"%s\" list=\"files\">\n"
          "<div class=\"input-group-btn\">\n"
            "<button type=\"button\" class=\"btn btn-default\" data-toggle=\"filedialog\" data-target=\"#select-firmware\" data-input=\"#input-flash_vfs\">Select</button>\n"
          "</div>\n"
        "</div>\n"
        "<span class=\"help-block\">\n"
          "<p>SD card root: <code>/sd/</code></p>\n"
        "</span>\n"
      "</div>\n"
    "</div>\n"
    , mru.c_str());

  c.print("<datalist id=\"files\">");
  if (mru != "")
    c.printf("<option value=\"%s\">", c.encode_html(mru).c_str());
  DIR *dir;
  struct dirent *dp;
  if ((dir = opendir("/sd")) != NULL) {
    while ((dp = readdir(dir)) != NULL) {
      if (strstr(dp->d_name, ".bin") || strstr(dp->d_name, ".done"))
        c.printf("<option value=\"/sd/%s\">", c.encode_html(dp->d_name).c_str());
    }
    closedir(dir);
  }
  c.print("</datalist>");

  c.input_button("default", "Flash now", "action", "flash-vfs");
  c.form_end();

  c.print(
      "</div>"
    "</div>");

  if (has_factory) {
    c.panel_end(
      "<p>The module can store up to three firmware images in a factory and two OTA partitions.</p>"
      "<p>Flashing from web or file writes alternating to the OTA partitions, the factory partition remains unchanged.</p>"
      "<p>You can flash the factory partition via USB, see developer manual for details.</p>");
  }
  else {
    c.panel_end(
      "<p>The module can store up to two firmware images in a the two OTA partitions.</p>"
      "<p>Flashing from web or file writes alternating to the OTA partitions.</p>");
  }

  // Title & changelog are filled in asynchronously by the updatecheck script:
  c.print(
    "<div class=\"modal fade\" id=\"version-dialog\" role=\"dialog\" data-backdrop=\"static\" data-keyboard=\"false\">"
      "<div class=\"modal-dialog modal-lg\">"
        "<div class=\"modal-content\">"
          "<div class=\"modal-header\">"
            "<button type=\"button\" class=\"close\" data-dismiss=\"modal\">&times;</button>"
            "<h4 class=\"modal-title\">Version info <span id=\"ota-version-title\"></span></h4>"
          "</div>"
          "<div class=\"modal-body\">"
            "<pre id=\"ota-changelog\">Loading&hellip;</pre>"
          "</div>"
          "<div class=\"modal-footer\">"
            "<button type=\"button\" class=\"btn btn-default\" data-dismiss=\"modal\">Close</button>"
          "</div>"
        "</div>"
      "</div>"
    "</div>");

  c.print(
    "<div class=\"modal fade\" id=\"flash-dialog\" role=\"dialog\" data-backdrop=\"static\" data-keyboard=\"false\">"
      "<div class=\"modal-dialog modal-lg\">"
        "<div class=\"modal-content\">"
          "<div class=\"modal-header\">"
            "<button type=\"button\" class=\"close\" data-dismiss=\"modal\">&times;</button>"
            "<h4 class=\"modal-title\">Flashing…</h4>"
          "</div>"
          "<div class=\"modal-body\">"
            "<div id=\"upload-progress\" class=\"progress\" style=\"display:none\">"
              "<div id=\"upload-progress-bar\" class=\"progress-bar\" role=\"progressbar\" "
                "aria-valuenow=\"0\" aria-valuemin=\"0\" aria-valuemax=\"100\" style=\"width:0%\">0%</div>"
            "</div>"
            "<pre id=\"output\"></pre>"
          "</div>"
          "<div class=\"modal-footer\">"
            "<button type=\"button\" class=\"btn btn-danger action-abort\" style=\"display:none\">Abort</button>"
            "<button type=\"button\" class=\"btn btn-default action-reboot\">Reboot now</button>"
            "<button type=\"button\" class=\"btn btn-default action-close\">Close</button>"
          "</div>"
        "</div>"
      "</div>"
    "</div>"
    "\n"
    "<div class=\"filedialog\" id=\"select-firmware\" data-options='{\n"
      "\"title\": \"Select firmware file\",\n"
      "\"path\": \"/sd/\",\n"
      "\"quicknav\": [\"/sd/\", \"/sd/firmware/\"],\n"
      "\"filter\": \"\\\\.(bin|done)$\",\n"
      "\"sortBy\": \"date\",\n"
      "\"sortDir\": -1,\n"
      "\"showNewDir\": false\n"
    "}' />\n"
    "\n"
    "<script>\n"
      "var fwxhr = null;"
      "function setloading(sel, on){"
        "$(sel+\" button:not(.action-abort)\").prop(\"disabled\", on);"
        "$(sel+\" .action-abort\").prop(\"disabled\", false).toggle(on);"
        "if (on) $(sel).addClass(\"loading\");"
        "else $(sel).removeClass(\"loading\");"
      "}"
      // Fetch the server's available version in the background so the page itself
      // loads instantly (the check is a blocking HTTP request to the OTA server):
      "$.ajax({ url: \"" + p.uri + "?action=updatecheck\", dataType: \"json\", timeout: 90000 })"
        ".done(function(d){"
          "var v = (d.version || \"\").trim();"
          "var s = $(\"#ota-server-version\").removeClass(\"text-muted\");"
          "if (!v) { s.addClass(\"text-warning\").text(\"no response from update server\");"
            "$(\"#ota-changelog\").text(\"No response from the update server.\"); return; }"
          "s.text(v);"
          "if (d.update) s.addClass(\"text-success\").append(\" \\u2014 update available\");"
          "$(\"#ota-version-title\").text(v);"
          "$(\"#ota-changelog\").text((d.changelog || \"\").trim() || \"(no changelog provided)\");"
          "$(\"#ota-versioninfo-btn\").prop(\"disabled\", false);"
        "})"
        ".fail(function(){"
          "$(\"#ota-server-version\").removeClass(\"text-muted\").addClass(\"text-warning\").text(\"update check failed\");"
          "$(\"#ota-changelog\").text(\"Update check failed (no network, or the update server is unreachable).\");"
        "});"
      // Upload progress bar control: a pct sets the bar width; mode 'indeterminate'
      // shows an animated striped full bar (used while the module finalises the
      // flash, when no byte count is meaningful); call fwbar(null) to hide it.
      "function fwbar(o){"
        "var box = $(\"#upload-progress\"), bar = $(\"#upload-progress-bar\");"
        "if (!o) { box.hide(); return; }"
        "box.show();"
        "bar.removeClass(\"progress-bar-striped active progress-bar-success progress-bar-danger\");"
        "if (o.klass) bar.addClass(o.klass);"
        "if (o.mode == \"indeterminate\") {"
          "bar.addClass(\"progress-bar-striped active\").css(\"width\",\"100%\").attr(\"aria-valuenow\",100);"
        "} else {"
          "var p = Math.max(0, Math.min(100, o.pct || 0));"
          "bar.css(\"width\", p+\"%\").attr(\"aria-valuenow\", p);"
        "}"
        "bar.text(o.text || \"\");"
      "}"
      // --- shared flash-dialog helpers (used by every flash method) --------
      // Reset the dialog's reboot button to its idle (secondary) style.
      "function flashReset(){"
        "$(\".action-reboot\").removeClass(\"btn-primary\").addClass(\"btn-default\");"
      "}"
      // Open the flash dialog with an initial message and an animated bar.
      "function flashOpen(msg){"
        "flashReset();"
        "$(\"#output\").text(msg);"
        "fwbar({ mode: \"indeterminate\", text: \"Working\\u2026\" });"
        "setloading(\"#flash-dialog\", true);"
        "$(\"#flash-dialog\").modal(\"show\");"
      "}"
      // A flash succeeded if its output reports the new boot target.
      "function flashSucceeded(text){"
        "return /flash was successful|Next boot will be from/i.test(text);"
      "}"
      // Finalise the dialog: colour the bar; on success highlight Reboot.
      "function flashFinish(ok){"
        "setloading(\"#flash-dialog\", false);"
        "if (ok) {"
          "fwbar({ pct: 100, text: \"Done\", klass: \"progress-bar-success\" });"
          "$(\"#output\").append(\"\\nReboot to activate the new firmware.\");"
          "$(\".action-reboot\").removeClass(\"btn-default\").addClass(\"btn-primary\");"
        "} else {"
          "var aborted = /aborted by user/i.test($(\"#output\").text());"
          "fwbar({ pct: 100, text: aborted ? \"Aborted\" : \"Failed\", klass: \"progress-bar-danger\" });"
        "}"
      "}"
      // loadcmd stream filter: drive the progress bar from the command's text
      // output, then hand the chunk to the standard renderer.
      "function flashFilter(msg){"
        "if (msg && msg.text) {"
          "var m = msg.text.match(/(\\d+)%/g);"
          "if (m && m.length) {"
            "var pct = parseInt(m[m.length-1]);"
            "if (pct >= 100) fwbar({ mode: \"indeterminate\", text: \"Finalising\\u2026 (writing to flash)\" });"
            "else fwbar({ pct: pct, text: pct + \"%\" });"
          "} else if (/complete|boot partition|Finalising|Writing/i.test(msg.text)) {"
            "fwbar({ mode: \"indeterminate\", text: \"Finalising\\u2026 (writing to flash)\" });"
          "}"
        "}"
        "return standardTextFilter(msg);"
      "}"
      // Run a flash shell command, streaming its output into the dialog.
      "function runFlashCmd(cmd){"
        "flashOpen(\"Processing\\u2026 (do not interrupt, may take some minutes)\\n\");"
        "loadcmd(cmd, \"+#output\", flashFilter).done(function(resp){"
          "flashFinish(flashSucceeded(resp));"
        // Transport failure (connection lost / loadcmd inactivity timeout): the
        // command keeps running on the module, we just stopped watching it.
        "}).fail(function(){"
          "$(\"#output\").append(\"\\nLost contact with the module; the flash may still be running. Check 'ota status' before rebooting.\");"
          "flashFinish(false);"
        "});"
      "}"
      // --- network state check for downloads (m.net.type) ------------------
      // Checked on click, so a network change after page load is taken into
      // account. Downloads from the module's own wifi AP network (192.168.4.x)
      // need neither internet access nor the modem, so they are always allowed.
      "var netmsg = {"
        "modem: \"<p class=\\\"lead\\\"><strong>Using cellular modem connection for internet.</strong></p>"
          "<p>Downloads from public servers will currently be done via cellular network. Be aware update files are &gt;4 MB, "
          "which may exceed your data plan and need some time depending on your link speed.</p>"
          "<p>You can also flash locally from a wifi network IP address.</p>\","
        "none: \"<p class=\\\"lead\\\"><strong>No internet access.</strong></p>"
          "<p>The module has neither a wifi nor a cellular internet connection, so flashing from a public server is currently not possible.</p>"
          "<p>You can still flash from an AP network local IP address (<code>192.168.4.x</code>).</p>\""
      "};"
      "function isLocalAP(url){"
        "return /^([a-z]+:\\/\\/)?192\\.168\\.4\\.\\d+([:\\/]|$)/i.test(url.trim());"
      "}"
      "function netCheck(url, proceed){"
        "var type = metrics[\"m.net.type\"];"
        "if (isLocalAP(url) || (type != \"modem\" && type != \"none\")) {"
          "proceed();"
        "} else if (type == \"modem\") {"
          "confirmdialog(\"Download via cellular?\", netmsg.modem, [\"Cancel\", \"Continue\"], function(ok){"
            "if (ok) proceed();"
          "});"
        "} else {"
          "confirmdialog(\"Download not possible\", netmsg.none, [\"Close\"]);"
        "}"
      "}"
      "$(\"#flash-net-alert\").on(\"msg:metrics\", function(e, update){"
        "if (update && !(\"m.net.type\" in update)) return;"
        "var msg = netmsg[metrics[\"m.net.type\"]];"
        "$(this).html(msg ? \"<div class=\\\"alert alert-warning\\\">\" + msg + \"</div>\" : \"\");"
      "}).trigger(\"msg:metrics\");"
      "$(\".action-update-now\").on(\"click\", function(ev){"
        "var server = $(\"input[name=server]\").val() || \"https://api.openvehicles.com/firmware/ota\";"
        "var tag = $(\"input[name=tag]\").val() || \"main\";"
        "var hardware = \"" + hardware + "\";"
        "var url = server.replace(/\\/$/, \"\") + \"/\" + hardware + \"/\" + tag + \"/ovms3.bin\";"
        "netCheck(url, function(){ runFlashCmd(\"ota flash http \" + url); });"
        "ev.stopPropagation();"
        "return false;"
      "});"
      "$(\".section-flash button\").on(\"click\", function(ev){"
        "var action = $(this).attr(\"value\");"
        "if (!action) return;"
        "if (action == \"flash-http\") {"
          // An empty URL makes 'ota flash http' download from the saved update server:
          "var url = $(\"input[name=flash_http]\").val();"
          "netCheck(url || \"" + json_encode(ota_server) + "\", function(){ runFlashCmd(\"ota flash http \" + url); });"
        "}"
        "else if (action == \"flash-vfs\") {"
          "runFlashCmd(\"ota flash vfs \" + $(\"input[name=flash_vfs]\").val());"
        "}"
        "else {"
          "flashOpen(\"\");"
          "$(\"#output\").text(\"Unknown action.\");"
          "flashFinish(false);"
        "}"
        "ev.stopPropagation();"
        "return false;"
      "});"
      "$(\".action-abort\").on(\"click\", function(ev){"
        "$(this).prop(\"disabled\", true);"
        "fwbar({ mode: \"indeterminate\", text: \"Aborting\\u2026\" });"
        "if (fwxhr) {"
          "fwxhr.abort();"
        "} else {"
          "$.get(\"" + p.uri + "?action=abort\");"
        "}"
        "ev.stopPropagation();"
        "return false;"
      "});"
      "$(\".action-reboot\").on(\"click\", function(ev){"
        "$(\"#flash-dialog\").removeClass(\"fade\").modal(\"hide\");"
        "loaduri(\"#main\", \"post\", \"/cfg/firmware\", { \"action\": \"reboot\" });"
      "});"
      "$(\".action-close\").on(\"click\", function(ev){"
        "$(\"#flash-dialog\").removeClass(\"fade\").modal(\"hide\");"
        "loaduri(\"#main\", \"get\", \"/cfg/firmware\");"
      "});"
      // Browse: the native file input is hidden; the styled button and the
      // read-only name field both open it, and its name is shown on selection.
      "$(\"#fw-choose-btn, #input-flash_upload_name\").on(\"click\", function(){"
        "$(\"#input-flash_upload\").click();"
      "});"
      "$(\"#input-flash_upload\").on(\"change\", function(){"
        "$(\"#input-flash_upload_name\").val(this.files && this.files.length ? this.files[0].name : \"\");"
      "});"
      // Upload & flash: stream the selected file to /api/firmware/upload (the
      // session cookie authorizes the request); show progress in the flash dialog.
      "$(\"#fw-upload-btn\").on(\"click\", function(ev){"
        "ev.stopPropagation();"
        "var input = document.getElementById(\"input-flash_upload\");"
        "if (!input.files || !input.files.length) {"
          "confirmdialog(\"Upload firmware\", \"Please select a firmware file first.\", [\"Close\"]);"
          "return false;"
        "}"
        "var file = input.files[0];"
        "var fd = new FormData();"
        "fd.append(\"file\", file, file.name);"
        "flashReset();"
        "$(\"#output\").text(\"Uploading firmware (do not interrupt)…\\n\");"
        "fwbar({ pct: 0, text: \"0%\" });"
        "setloading(\"#flash-dialog\", true);"
        "$(\"#flash-dialog\").modal(\"show\");"
        "var xhr = fwxhr = new XMLHttpRequest();"
        // Pass the size so the module erases only what's needed (faster start) and
        // can reject an oversized image up front:
        "xhr.open(\"POST\", \"/api/firmware/upload?size=\" + file.size, true);"
        "xhr.upload.onprogress = function(e){"
          // No length => can't show a percentage; show an animated 'working' bar:
          "if (!e.lengthComputable) { fwbar({ mode: \"indeterminate\", text: \"Uploading…\" }); return; }"
          "var pct = Math.round((e.loaded / e.total) * 100);"
          "if (pct >= 100) fwbar({ mode: \"indeterminate\", text: \"Finalising… (writing to flash)\" });"
          "else fwbar({ pct: pct, text: pct + \"%\" });"
        "};"
        // Body fully sent; the module is still writing the last of it to flash:
        "xhr.upload.onload = function(){"
          "fwbar({ mode: \"indeterminate\", text: \"Finalising… (writing to flash)\" });"
        "};"
        "xhr.onload = function(){"
          "fwxhr = null;"
          "if (xhr.status == 200) {"
            "$(\"#output\").text(xhr.responseText);"
            "flashFinish(true);"
          "} else {"
            "$(\"#output\").text(\"Error \" + xhr.status + \": \" + xhr.responseText);"
            "flashFinish(false);"
          "}"
        "};"
        "xhr.onerror = function(){"
          "fwxhr = null;"
          "$(\"#output\").text(\"Error: upload failed (connection lost).\");"
          "flashFinish(false);"
        "};"
        "xhr.onabort = function(){"
          "fwxhr = null;"
          "$.get(\"" + p.uri + "?action=abort\");"
          "$(\"#output\").append(\"Error: OTA flash aborted by user\\n\");"
          "flashFinish(false);"
        "};"
        "xhr.send(fd);"
        "return false;"
      "});"
    "</script>");

  c.done();
}


/**
 * AuthorizeMultipart: re-check cookie/apikey auth for a multipart request.
 *
 * Multipart uploads never pass through FindPage()/PageEntry::Serve(), so the
 * standard auth check does not run for them. We mirror PageEntry::Serve here:
 * open if no module password is set, else require a valid session cookie or a
 * matching ?apikey= parameter.
 */
bool OvmsWebServer::AuthorizeMultipart(mg_http_message *hm)
{
  // No module password configured => web access is open:
  if (MyConfig.GetParamValue("password", "module").empty())
    return true;
  // Valid session cookie?
  if (GetSession(hm) != NULL)
    return true;
  // Or an apikey (= admin password) passed as a query parameter:
  char buf[64];
  if (mg_http_get_var(&hm->query, "apikey", buf, sizeof(buf)) > 0 &&
      CheckLogin("admin", buf))
    return true;
  return false;
}


/**
 * HttpFirmwareUpload: multipart firmware upload -> OTA partition
 *
 * Mongoose 7 delivers the complete HTTP request in one MG_EV_HTTP_MSG event.
 * The body is still in the connection receive buffer, so iterate its multipart
 * parts and feed the first part carrying a filename to the OTA stream API.
 */

void HttpFirmwareUpload::Process(mg_connection* nc, mg_http_message* hm)
{
  // The client passes the image size as ?size=<bytes> so the OTA layer erases
  // only what's needed (faster start) instead of the whole partition:
  size_t expected = 0;
  char sizebuf[24];
  if (mg_http_get_var(&hm->query, "size", sizebuf, sizeof(sizebuf)) > 0)
    expected = (size_t) strtoul(sizebuf, NULL, 10);

  bool flashing = false;
  bool ok = false;
  size_t received = 0;
  std::string target;
  std::string err;
  int code = 200;
  std::string response;

  size_t ofs = 0;
  struct mg_http_part part;
  while ((ofs = mg_http_next_multipart(hm->body, ofs, &part)) > 0) {
    // Only act on the first part carrying a filename (the image); ignore any
    // other form fields, and any further parts once we're done:
    if (part.filename.len == 0 || flashing || ok)
      continue;

    if (MyOTA.StreamFlashBegin(expected, err) != ESP_OK) {
      ESP_LOGW(TAG, "Firmware upload: cannot start flash: %s", err.c_str());
      code = 409;
      response = "Error: " + err + "\n";
      break;
    }
    flashing = true;
    received = 0;
    ESP_LOGI(TAG, "Firmware upload: receiving '%.*s'",
      (int) part.filename.len, part.filename.buf);

    if (MyOTA.StreamFlashWrite(part.body.buf, part.body.len, err) != ESP_OK) {
      // StreamFlashWrite() has already aborted & unlocked the session:
      flashing = false;
      ESP_LOGE(TAG, "Firmware upload: flash write failed: %s", err.c_str());
      code = 500;
      response = "Error: " + err + "\n";
      break;
    }
    received += part.body.len;

    const char* tgt = MyOTA.m_stream_target ? MyOTA.m_stream_target->label : "?";
    if (MyOTA.StreamFlashFinish(err) != ESP_OK) {
      flashing = false;
      ESP_LOGE(TAG, "Firmware upload: finalise failed: %s", err.c_str());
      code = 500;
      response = "Error: " + err + "\n";
      break;
    }
    flashing = false;
    ok = true;
    target = tgt;
    ESP_LOGI(TAG, "Firmware upload: flashed %u bytes, next boot from '%s'",
      (unsigned) received, target.c_str());
  }

  if (flashing) {
    // Safety net: discard a partially written image:
    MyOTA.StreamFlashAbort();
    flashing = false;
  }

  if (ok) {
    char buf[160];
    snprintf(buf, sizeof(buf),
      "OTA flash was successful\n  Flashed %u bytes\n  Next boot will be from '%s'\n",
      (unsigned) received, target.c_str());
    response = buf;
  }
  else if (response.empty()) {
    code = 400;
    response = "Error: no firmware file received\n";
  }

  mg_http_reply(nc, code, "Content-Type: text/plain; charset=utf-8\r\n", "%s",
    response.c_str());
}
#endif
