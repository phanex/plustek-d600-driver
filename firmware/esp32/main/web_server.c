/*
 * web_server.c — Clean product Web UI, REST API, and OTA updater for Plustek D600.
 */

#include "web_server.h"
#include "app_config.h"
#include "gl843_sequences.h"
#include "scanner_app.h"
#include "uploader.h"
#include "wifi_mgr.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "web_srv";
static httpd_handle_t s_srv = NULL;
static volatile int64_t s_last_http_us = 0;

static void touch_http(void)
{
    s_last_http_us = esp_timer_get_time();
}

static const char INDEX_HTML[] =
"<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>Plustek D600 Scanner</title>"
"<style>"
":root{--bg:#0b1120;--card:#111827;--bd:#1f2937;--tx:#f1f5f9;--mut:#94a3b8;--pri:#0284c7;--prih:#0369a1;--ok:#10b981;--warn:#d97706;--err:#ef4444;}"
"*{box-sizing:border-box}body{font-family:system-ui,-apple-system,sans-serif;background:var(--bg);color:var(--tx);margin:0;padding:18px;}"
".app{max-width:620px;margin:0 auto;display:grid;gap:14px;}"
".hdr{display:flex;justify-content:space-between;align-items:center;gap:10px;background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:14px 18px;}"
".hdr h1{margin:0;font-size:1.15rem;font-weight:700;letter-spacing:-.01em;}"
".pill{padding:5px 11px;border-radius:999px;font-size:.78rem;font-weight:600;background:#1e293b;color:#cbd5e1;white-space:nowrap;}"
".pill.ready{background:rgba(16,185,129,.16);color:#34d399;}.pill.busy{background:rgba(2,132,199,.22);color:#38bdf8;}.pill.err{background:rgba(239,68,68,.18);color:#f87171;}"
".tabs{display:grid;grid-template-columns:repeat(3,1fr);gap:6px;background:var(--card);padding:5px;border-radius:10px;border:1px solid var(--bd);}"
".tab{background:transparent;color:var(--mut);border:0;border-radius:7px;padding:9px;font-weight:600;font-size:.88rem;cursor:pointer;}"
".tab.act{background:var(--pri);color:#fff;}"
".card{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:18px;display:grid;gap:14px;}"
".pane{display:none;}.pane.act{display:grid;gap:14px;}"
".lbl{font-size:.8rem;color:var(--mut);font-weight:600;margin-bottom:6px;display:block;}"
".seg{display:grid;grid-auto-flow:column;grid-auto-columns:1fr;gap:6px;background:var(--bg);padding:4px;border-radius:9px;border:1px solid var(--bd);}"
".seg button{background:transparent;color:var(--mut);border:0;border-radius:6px;padding:9px 8px;font-weight:600;font-size:.86rem;cursor:pointer;}"
".seg button.act{background:#1e293b;color:#fff;box-shadow:inset 0 0 0 1px #38bdf8;}"
".actions{display:flex;gap:10px;flex-wrap:wrap;margin-top:4px;}"
".btn{border:0;border-radius:9px;padding:11px 18px;font-weight:600;font-size:.92rem;cursor:pointer;color:#fff;background:var(--pri);}"
".btn:hover{background:var(--prih);}.btn.sec{background:#334155;}.btn.sec:hover{background:#475569;}"
".btn.warn{background:var(--warn);}.btn.err{background:var(--err);}.btn.sm{padding:7px 12px;font-size:.82rem;}"
".btn:disabled{opacity:.45;cursor:not-allowed;}"
".grow{flex:1;}"
"input,select,textarea{width:100%;background:var(--bg);color:var(--tx);border:1px solid #334155;border-radius:8px;padding:9px 11px;font-size:.9rem;}"
"textarea{font-family:monospace;font-size:.76rem;min-height:76px;}"
".row2{display:grid;grid-template-columns:1fr 1fr;gap:10px;}"
"@media(max-width:520px){.row2{grid-template-columns:1fr;}}"
".chk{display:flex;align-items:center;gap:8px;font-size:.88rem;color:#cbd5e1;cursor:pointer;}.chk input{width:auto;}"
".sub{font-size:.82rem;color:var(--mut);margin-top:-6px;}"
".note{font-size:.84rem;min-height:1.1em;color:#34d399;}"
".note.bad{color:#f87171;}"
"details{border-top:1px solid var(--bd);padding-top:10px;}summary{cursor:pointer;font-size:.84rem;color:var(--mut);font-weight:600;}"
".diag{font-size:.8rem;color:var(--mut);line-height:1.6;margin-top:8px;font-family:monospace;}"
"</style></head><body><div class='app'>"

"<div class='hdr'><div><h1>Plustek D600</h1><div class='sub' id='sub' style='margin-top:2px'>Checking status…</div></div>"
"<div style='display:flex;gap:8px;align-items:center'><span class='pill busy' id='bpill' style='display:none'></span><span class='pill' id='pill'>…</span></div></div>"

"<div class='tabs'>"
"<button class='tab act' onclick='showTab(0)'>Scan</button>"
"<button class='tab' onclick='showTab(1)'>Sidecar &amp; TLS</button>"
"<button class='tab' onclick='showTab(2)'>Wi-Fi &amp; System</button>"
"</div>"

"<div class='pane act' id='p0'><div class='card'>"
"<div><span class='lbl'>Side</span><div class='seg' id='g_side'>"
"<button data-v='front' onclick='pick(\"side\",\"front\")'>Front</button>"
"<button data-v='back' onclick='pick(\"side\",\"back\")'>Back</button>"
"<button data-v='duplex' onclick='pick(\"side\",\"duplex\")'>Duplex</button></div></div>"

"<div class='row2'>"
"<div><span class='lbl'>Resolution</span><div class='seg' id='g_dpi'>"
"<button data-v='300' onclick='pick(\"dpi\",300)'>300 DPI</button>"
"<button data-v='600' onclick='pick(\"dpi\",600)'>600 DPI</button></div></div>"
"<div><span class='lbl'>Color Mode</span><div class='seg' id='g_color'>"
"<button data-v='color' onclick='pick(\"color\",\"color\")'>Color</button>"
"<button data-v='gray' onclick='pick(\"color\",\"gray\")'>Gray</button>"
"<button data-v='bw' onclick='pick(\"color\",\"bw\")'>B&amp;W</button></div></div></div>"
"<label class='chk'><input type='checkbox' id='passthrough'> Passthrough</label>"

"<div class='actions'>"
"<button class='btn grow' id='bscan' onclick='doScan()'>Scan Now</button>"
"<button class='btn sec' id='beject' onclick='doEject()'>Eject</button>"
"<button class='btn err' id='bstop' style='display:none' onclick='doStop()'>Stop</button></div>"
"<div class='actions' style='justify-content:space-between;align-items:center'>"
"<button class='btn sec sm' onclick='saveBtnDefault()'>Set as Single-Click</button>"
"<span class='note' id='m_scan'></span></div>"
"<details><summary>Button Actions</summary>"
"<div style='display:grid;gap:8px;margin-top:10px' id='btn_cfg'>"
"<div class='row2'><div><label class='lbl'>Single Click</label><select id='b1_act' onchange='togB()'><option value='scan'>Scan</option><option value='eject'>Eject</option><option value='none'>Off</option></select>"
"<label class='chk' id='b1_ptw' style='margin-top:6px;font-size:.82rem'><input type='checkbox' id='b1_pt'> Passthrough</label></div>"
"<div class='row2' id='b1_p'><div><label class='lbl'>Side / DPI</label><select id='b1_sd'><option value='front|300'>Front 300</option><option value='front|600'>Front 600</option><option value='back|300'>Back 300</option><option value='back|600'>Back 600</option><option value='duplex|300'>Duplex 300</option><option value='duplex|600'>Duplex 600</option></select></div>"
"<div><label class='lbl'>Color</label><select id='b1_c'><option value='color'>Color</option><option value='gray'>Gray</option><option value='bw'>B&amp;W</option></select></div></div></div>"
"<div class='row2'><div><label class='lbl'>Double Click</label><select id='b2_act' onchange='togB()'><option value='scan'>Scan</option><option value='eject'>Eject</option><option value='none'>Off</option></select>"
"<label class='chk' id='b2_ptw' style='margin-top:6px;font-size:.82rem'><input type='checkbox' id='b2_pt'> Passthrough</label></div>"
"<div class='row2' id='b2_p'><div><label class='lbl'>Side / DPI</label><select id='b2_sd'><option value='front|300'>Front 300</option><option value='front|600'>Front 600</option><option value='back|300'>Back 300</option><option value='back|600'>Back 600</option><option value='duplex|300'>Duplex 300</option><option value='duplex|600'>Duplex 600</option></select></div>"
"<div><label class='lbl'>Color</label><select id='b2_c'><option value='color'>Color</option><option value='gray'>Gray</option><option value='bw'>B&amp;W</option></select></div></div></div>"
"<div class='row2'><div><label class='lbl'>Triple Click</label><select id='b3_act' onchange='togB()'><option value='eject'>Eject</option><option value='scan'>Scan</option><option value='wifi_ap'>Setup Wi-Fi</option><option value='none'>Off</option></select>"
"<label class='chk' id='b3_ptw' style='margin-top:6px;font-size:.82rem'><input type='checkbox' id='b3_pt'> Passthrough</label></div>"
"<div class='row2' id='b3_p'><div><label class='lbl'>Side / DPI</label><select id='b3_sd'><option value='front|300'>Front 300</option><option value='front|600'>Front 600</option><option value='back|300'>Back 300</option><option value='back|600'>Back 600</option><option value='duplex|300'>Duplex 300</option><option value='duplex|600'>Duplex 600</option></select></div>"
"<div><label class='lbl'>Color</label><select id='b3_c'><option value='color'>Color</option><option value='gray'>Gray</option><option value='bw'>B&amp;W</option></select></div></div></div>"
"<div class='row2' style='align-items:center'><label class='lbl' style='margin:0'>Click Window, ms</label>"
"<input id='btn_window_ms' type='number' min='200' max='1500' step='50'></div>"
"<label class='chk'><input type='checkbox' id='btn_dry_run'> Dry-run button test</label>"
"<div class='actions'><button class='btn sm' onclick='saveBtnRules()'>Save Button Actions</button>"
"<span class='note' id='m_btn'></span></div></div></details>"
"</div></div>"

"<div class='pane' id='p1'><div class='card'>"
"<div><label class='lbl'>Upload URL</label>"
"<input id='upload_url' placeholder='https://paperless-sidecar.local/upload'></div>"
"<div class='row2'>"
"<div><label class='lbl'>Auth Header</label><input id='auth_header' placeholder='Authorization'></div>"
"<div><label class='lbl'>Auth Token <span id='ats'></span></label>"
"<input id='auth_token' type='password' placeholder='Leave blank to keep'></div></div>"
"<label class='chk'><input type='checkbox' id='auto_upload'> Auto-upload scans</label>"
"<label class='chk'><input type='checkbox' id='auto_eject'> Auto-eject after scan</label>"
"<div><label class='lbl'>TLS Mode</label>"
"<select id='tls_mode' onchange='toggleTls()'>"
"<option value='std'>Standard HTTPS</option>"
"<option value='skip'>Skip Verify</option>"
"<option value='custom'>Custom CA / mTLS</option></select></div>"
"<div id='tls_box' style='display:none;gap:10px'>"
"<div><label class='lbl'>Server CA Certificate</label><textarea id='tls_ca_pem' placeholder='-----BEGIN CERTIFICATE-----'></textarea></div>"
"<div><label class='lbl'>Client Certificate</label><textarea id='tls_client_cert'></textarea></div>"
"<div><label class='lbl'>Client Private Key <span id='cks'></span></label><textarea id='tls_client_key' placeholder='Leave blank to keep'></textarea></div>"
"</div>"
"<div class='actions'>"
"<button class='btn grow' onclick='saveSidecar()'>Save Sidecar Settings</button>"
"<button class='btn sec' onclick='testConn()'>Test Connection</button></div>"
"<div class='note' id='m_side'></div>"
"</div></div>"

"<div class='pane' id='p2'><div class='card'>"
"<div class='row2'>"
"<div><label class='lbl'>Wi-Fi SSID</label><input id='wifi_ssid'></div>"
"<div><label class='lbl'>Wi-Fi Password <span id='wps'></span></label><input id='wifi_pass' type='password' placeholder='Leave blank to keep'></div></div>"
"<div><label class='lbl'>Device Hostname</label><input id='hostname'></div>"
"<div class='row2'>"
"<div><label class='lbl'>Idle Reminder (min, 0=off)</label><input id='idle_remind_min' type='number' min='0' max='1440'></div>"
"<div><label class='lbl'>Admin Auto-Off (min)</label><input id='admin_timeout_min' type='number' min='1' max='120'></div></div>"
"<label class='chk'><input type='checkbox' id='outbound_only'> Outbound-Only mode (Web UI off until BOOT button)</label>"
"<div class='actions'><button class='btn' onclick='saveWifi()'>Save System &amp; Wi-Fi</button>"
"<span class='note' id='m_wifi'></span></div>"
"<div style='border-top:1px solid var(--bd);padding-top:12px'>"
"<label class='lbl'>Firmware Update</label>"
"<div class='actions'><input id='otaf' type='file' accept='.bin' style='flex:1'>"
"<button class='btn warn' onclick='doOta()'>Install Update</button></div>"
"<div class='note' id='m_ota'></div></div>"
"<details><summary>Diagnostics &amp; Reset</summary>"
"<div class='diag' id='diag'>Loading…</div>"
"<div class='actions' style='margin-top:8px'><button class='btn err sm' onclick='resetCfg()'>Factory Reset</button></div>"
"</details>"
"</div></div>"

"</div><script>"
"let sel={side:'front',dpi:300,color:'color'};"
"function showTab(i){document.querySelectorAll('.tab').forEach((b,idx)=>b.classList.toggle('act',idx===i));"
"document.querySelectorAll('.pane').forEach((p,idx)=>p.classList.toggle('act',idx===i));}"
"function pick(k,v){sel[k]=v;renderSeg();}"
"function renderSeg(){['side','dpi','color'].forEach(k=>{document.querySelectorAll('#g_'+k+' button').forEach(b=>{"
"b.classList.toggle('act',String(b.dataset.v)===String(sel[k]));});});}"
"function setMsg(id,txt,bad){const e=document.getElementById(id);e.textContent=txt;e.className='note'+(bad?' bad':'');}"
"function toggleTls(){document.getElementById('tls_box').style.display=document.getElementById('tls_mode').value==='custom'?'grid':'none';}"
"async function postJson(u,b){const r=await fetch(u,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(b)});"
"return {ok:r.ok,data:await r.json().catch(()=>({}))};}"
"async function doScan(){setMsg('m_scan','Starting scan…');const r=await postJson('/api/scan',{side:sel.side,dpi:sel.dpi,color:sel.color,"
"eject:document.getElementById('auto_eject').checked,passthrough:document.getElementById('passthrough').checked,"
"upload:document.getElementById('auto_upload').checked});"
"setMsg('m_scan',r.ok?'Scanning…':(r.data.error||'Busy'),!r.ok);refresh();}"
"async function doEject(){setMsg('m_scan','Ejecting…');const r=await postJson('/api/eject',{passthrough:document.getElementById('passthrough').checked});"
"setMsg('m_scan',r.ok?'Ejecting…':(r.data.error||'Busy'),!r.ok);refresh();}"
"async function doStop(){await postJson('/api/stop',{});setMsg('m_scan','Stopping…');refresh();}"
"async function saveBtnDefault(){const pt=document.getElementById('passthrough').checked;"
"const r=await postJson('/api/config',{default_side:sel.side,default_dpi:sel.dpi,default_color:sel.color,default_passthrough:pt,"
"btn_single:{action:'scan',side:sel.side,dpi:sel.dpi,color:sel.color,passthrough:pt}});"
"setMsg('m_scan',r.ok?'Saved for Single-Click button':'Save failed',!r.ok);loadCfg();}"
"function togB(){['b1','b2','b3'].forEach(p=>{const a=document.getElementById(p+'_act').value;"
"document.getElementById(p+'_p').style.display=a==='scan'?'grid':'none';"
"document.getElementById(p+'_ptw').style.display=(a==='scan'||a==='eject')?'flex':'none';});}"
"function setRuleUI(p,r){if(!r)return;document.getElementById(p+'_act').value=r.action||'none';"
"document.getElementById(p+'_sd').value=(r.side||'front')+'|'+(r.dpi||300);"
"document.getElementById(p+'_c').value=r.color||'color';"
"document.getElementById(p+'_pt').checked=!!r.passthrough;}"
"function getRuleUI(p){const [s,d]=document.getElementById(p+'_sd').value.split('|');"
"return {action:document.getElementById(p+'_act').value,side:s,dpi:+d,color:document.getElementById(p+'_c').value,"
"passthrough:document.getElementById(p+'_pt').checked};}"
"async function saveBtnRules(){const b={btn_single:getRuleUI('b1'),btn_double:getRuleUI('b2'),btn_triple:getRuleUI('b3'),"
"btn_window_ms:+document.getElementById('btn_window_ms').value||500,"
"btn_dry_run:document.getElementById('btn_dry_run').checked};"
"const r=await postJson('/api/config',b);setMsg('m_btn',r.ok?'Button actions saved':'Save failed',!r.ok);loadCfg();}"
"async function saveSidecar(){const tm=document.getElementById('tls_mode').value;"
"const b={upload_url:document.getElementById('upload_url').value,auth_header:document.getElementById('auth_header').value,"
"auth_token:document.getElementById('auth_token').value,auto_upload:document.getElementById('auto_upload').checked,"
"auto_eject:document.getElementById('auto_eject').checked,tls_skip_verify:(tm==='skip')};"
"if(tm==='custom'){b.tls_ca_pem=document.getElementById('tls_ca_pem').value;b.tls_client_cert=document.getElementById('tls_client_cert').value;"
"b.tls_client_key=document.getElementById('tls_client_key').value;}else{b.tls_ca_pem='';b.tls_client_cert='';}"
"const r=await postJson('/api/config',b);setMsg('m_side',r.ok?'Settings saved':'Failed to save',!r.ok);loadCfg();}"
"async function testConn(){setMsg('m_side','Testing connection…');const r=await postJson('/api/test_connection',{});"
"setMsg('m_side',r.data.msg||(r.ok?'Connected':'Failed'),!r.ok);}"
"async function saveWifi(){const r=await postJson('/api/config',{wifi_ssid:document.getElementById('wifi_ssid').value,"
"wifi_pass:document.getElementById('wifi_pass').value,hostname:document.getElementById('hostname').value,"
"idle_remind_min:+document.getElementById('idle_remind_min').value||0,"
"admin_timeout_min:+document.getElementById('admin_timeout_min').value||10,"
"outbound_only:document.getElementById('outbound_only').checked});"
"setMsg('m_wifi',r.ok?'Saved':'Save failed',!r.ok);loadCfg();}"
"async function resetCfg(){if(!confirm('Reset all scanner settings to defaults?'))return;"
"await fetch('/api/config/reset',{method:'POST'});loadCfg();setMsg('m_wifi','Settings reset');}"
"function doOta(){const f=document.getElementById('otaf').files[0];if(!f)return;"
"const xhr=new XMLHttpRequest();xhr.open('POST','/api/ota');"
"xhr.upload.onprogress=e=>{if(e.lengthComputable)setMsg('m_ota','Uploading '+Math.round(e.loaded*100/e.total)+'%…');};"
"xhr.onload=()=>{setMsg('m_ota','Update installed — rebooting…');};"
"xhr.onerror=()=>{setMsg('m_ota','Update failed',true);};xhr.send(f);}"
"async function loadCfg(){const r=await fetch('/api/config');const c=await r.json();"
"sel.side=c.default_side||'front';sel.dpi=c.default_dpi||300;sel.color=c.default_color||'color';renderSeg();"
"document.getElementById('passthrough').checked=!!c.default_passthrough;"
"['wifi_ssid','hostname','upload_url','auth_header','tls_ca_pem','tls_client_cert'].forEach(k=>{document.getElementById(k).value=c[k]||'';});"
"document.getElementById('auto_upload').checked=!!c.auto_upload;document.getElementById('auto_eject').checked=!!c.auto_eject;"
"setRuleUI('b1',c.btn_single);setRuleUI('b2',c.btn_double);setRuleUI('b3',c.btn_triple);togB();"
"document.getElementById('btn_window_ms').value=c.btn_window_ms||500;"
"document.getElementById('btn_dry_run').checked=!!c.btn_dry_run;"
"document.getElementById('idle_remind_min').value=(c.idle_remind_min!==undefined)?c.idle_remind_min:15;"
"document.getElementById('admin_timeout_min').value=c.admin_timeout_min||10;"
"document.getElementById('outbound_only').checked=!!c.outbound_only;"
"document.getElementById('tls_mode').value=c.tls_skip_verify?'skip':((c.tls_ca_pem||c.tls_client_cert||c.tls_client_key_set)?'custom':'std');toggleTls();"
"document.getElementById('wps').textContent=c.wifi_pass_set?'· saved':'';document.getElementById('ats').textContent=c.auth_token_set?'· saved':'';"
"document.getElementById('cks').textContent=c.tls_client_key_set?'· saved':'';}"
"let lastSeq=null,bTmr=null;"
"async function refresh(){try{const r=await fetch('/api/status');const d=await r.json();"
"const p=document.getElementById('pill'),bp=document.getElementById('bpill'),sub=document.getElementById('sub');let pt=d.state,pc='';"
"const busy=['BITING','SCANNING','UPLOADING','EJECTING'].includes(d.state);"
"if(!d.usb_connected){pt='Disconnected';pc='err';}else if(d.state==='PAPER_CLAMPED'){pt='Clamped';pc='ready';}"
"else if(d.state==='IDLE_EMPTY'){pt='Armed';}else if(busy){pt=d.state[0]+d.state.slice(1).toLowerCase()+'…';pc='busy';}"
"else if(d.state==='ERROR'){pt='Error';pc='err';}"
"p.textContent=pt;p.className='pill '+pc;"
"if(lastSeq===null){lastSeq=d.gesture_count;}else if(d.gesture_count!==lastSeq){lastSeq=d.gesture_count;"
"if(d.last_gesture){bp.textContent='Button: '+d.last_gesture;bp.style.display='inline-block';"
"clearTimeout(bTmr);bTmr=setTimeout(()=>{bp.style.display='none';},4000);}}"
"let parts=[];if(busy&&d.detail)parts.push(d.detail);"
"else if(!busy&&!d.server_ok)parts.push('Server unreachable');"
"else if(!busy&&d.last_bytes)parts.push(d.last_mode_name+' · '+d.last_msg);"
"sub.textContent=parts.join(' · ');"
"document.getElementById('bscan').disabled=busy||!d.usb_connected;document.getElementById('beject').disabled=busy||!d.usb_connected;"
"document.getElementById('bstop').style.display=busy?'inline-block':'none';"
"document.getElementById('diag').textContent=`IP: ${d.sta_ip||d.ap_ip} | Signal: ${d.rssi} dBm | USB: ${d.usb_connected?'OK':'No'} | Server: ${d.server_ok?'OK':'Fail'} | Sensor: R41=0x${d.reg41} B21=0x${d.bank21} | Slot: ${d.running_part} (${d.app_version})`;"
"}catch(e){}}"
"loadCfg();refresh();setInterval(refresh,600);"
"</script></body></html>";

static esp_err_t send_json_str(httpd_req_t *req, const char *json, int status_code)
{
    httpd_resp_set_type(req, "application/json");
    if (status_code == 400) httpd_resp_set_status(req, "400 Bad Request");
    else if (status_code == 409) httpd_resp_set_status(req, "409 Conflict");
    else if (status_code == 502) httpd_resp_set_status(req, "502 Bad Gateway");
    else if (status_code == 500) httpd_resp_set_status(req, "500 Internal Server Error");
    return httpd_resp_sendstr(req, json);
}

static char *read_req_body(httpd_req_t *req, size_t max_len, size_t *out_len)
{
    if (req->content_len <= 0 || (size_t)req->content_len > max_len) return NULL;
    char *buf = malloc((size_t)req->content_len + 1);
    if (!buf) return NULL;
    size_t got = 0;
    while (got < (size_t)req->content_len) {
        int r = httpd_req_recv(req, buf + got, (size_t)req->content_len - got);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            free(buf);
            return NULL;
        }
        got += (size_t)r;
    }
    buf[got] = '\0';
    if (out_len) *out_len = got;
    return buf;
}

static esp_err_t handle_index(httpd_req_t *req)
{
    touch_http();
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    return httpd_resp_send(req, INDEX_HTML, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t handle_get_status(httpd_req_t *req)
{
    scanner_app_status_t st;
    wifi_mgr_status_t wst;
    scanner_app_get_status(&st);
    wifi_mgr_get_status(&wst);

    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_app_desc_t *app_desc = esp_app_get_description();
    const gl843_mode_profile_t *prof = gl843_get_mode_profile(st.last_mode);

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "state", scanner_state_name(st.state));
    cJSON_AddStringToObject(root, "detail", st.detail);
    cJSON_AddNumberToObject(root, "cur_blocks", (double)st.cur_blocks);
    cJSON_AddNumberToObject(root, "cur_bytes", (double)st.cur_bytes);
    cJSON_AddBoolToObject(root, "usb_connected", st.usb_connected);
    cJSON_AddBoolToObject(root, "paper_present", st.paper_present);
    cJSON_AddBoolToObject(root, "button_pressed", st.button_pressed);
    cJSON_AddBoolToObject(root, "adf_sensor", st.adf_sensor);
    char hex_buf[8];
    snprintf(hex_buf, sizeof(hex_buf), "%02X", st.reg41);
    cJSON_AddStringToObject(root, "reg41", hex_buf);
    snprintf(hex_buf, sizeof(hex_buf), "%02X", st.bank21);
    cJSON_AddStringToObject(root, "bank21", hex_buf);

    cJSON_AddBoolToObject(root, "sta_connected", wst.sta_connected);
    cJSON_AddBoolToObject(root, "ap_active", wst.ap_active);
    cJSON_AddNumberToObject(root, "rssi", wst.rssi);
    cJSON_AddStringToObject(root, "ssid", wst.ssid);
    cJSON_AddStringToObject(root, "sta_ip", wst.sta_ip);
    cJSON_AddStringToObject(root, "ap_ip", wst.ap_ip);

    cJSON_AddNumberToObject(root, "psram_free", (double)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    cJSON_AddNumberToObject(root, "heap_free", (double)esp_get_free_heap_size());
    cJSON_AddStringToObject(root, "running_part", running ? running->label : "unknown");
    cJSON_AddStringToObject(root, "app_version", app_desc ? app_desc->version : "");

    cJSON_AddNumberToObject(root, "last_mode", (int)st.last_mode);
    cJSON_AddStringToObject(root, "last_mode_name", prof ? prof->name : "None");
    cJSON_AddNumberToObject(root, "last_blocks", (double)st.last_blocks);
    cJSON_AddNumberToObject(root, "last_bytes", (double)st.last_bytes);
    cJSON_AddNumberToObject(root, "last_duration_ms", (double)st.last_duration_ms);
    cJSON_AddNumberToObject(root, "last_http", st.last_http_status);
    cJSON_AddStringToObject(root, "last_err", esp_err_to_name(st.last_err));
    cJSON_AddStringToObject(root, "last_msg", st.last_msg);
    cJSON_AddStringToObject(root, "last_gesture", st.last_gesture);
    cJSON_AddNumberToObject(root, "gesture_count", (double)st.gesture_count);
    cJSON_AddBoolToObject(root, "snapshot_ready", st.snapshot_ready);
    cJSON_AddNumberToObject(root, "snapshot_bytes", (double)st.snapshot_bytes);
    cJSON_AddBoolToObject(root, "server_ok", st.server_ok);
    cJSON_AddBoolToObject(root, "admin_active", st.admin_active);
    cJSON_AddBoolToObject(root, "idle_reminded", st.idle_reminded);

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    esp_err_t rc = send_json_str(req, out ? out : "{}", 200);
    free(out);
    return rc;
}

static esp_err_t handle_get_config(httpd_req_t *req)
{
    char *json = app_config_to_json();
    if (!json) return send_json_str(req, "{\"error\":\"oom\"}", 500);
    esp_err_t rc = send_json_str(req, json, 200);
    free(json);
    return rc;
}

static esp_err_t handle_post_config(httpd_req_t *req)
{
    touch_http();
    size_t len = 0;
    char *body = read_req_body(req, 16384, &len);
    if (!body) return send_json_str(req, "{\"error\":\"invalid body\"}", 400);

    app_config_t *before = calloc(1, sizeof(app_config_t));
    app_config_t *after = calloc(1, sizeof(app_config_t));
    if (before) app_config_get(before);

    esp_err_t err = app_config_update_json(body, len);
    free(body);

    if (after) app_config_get(after);
    bool wifi_changed = (before && after) &&
                        (strcmp(before->wifi_ssid, after->wifi_ssid) != 0 ||
                         strcmp(before->wifi_pass, after->wifi_pass) != 0);
    free(before);
    free(after);

    if (err != ESP_OK) {
        return send_json_str(req, "{\"error\":\"invalid config json\"}", 400);
    }
    if (wifi_changed) {
        wifi_mgr_reconnect();
    }
    return send_json_str(req, "{\"ok\":true}", 200);
}

static esp_err_t handle_reset_config(httpd_req_t *req)
{
    app_config_reset();
    wifi_mgr_reconnect();
    return send_json_str(req, "{\"ok\":true}", 200);
}

static esp_err_t handle_test_connection(httpd_req_t *req)
{
    int http_code = 0;
    char msg[96] = {0};
    esp_err_t err = uploader_test_connection(&http_code, msg, sizeof(msg));

    cJSON *root = cJSON_CreateObject();
    bool ok = (err == ESP_OK && http_code >= 200 && http_code < 400);
    cJSON_AddBoolToObject(root, "ok", ok);
    cJSON_AddNumberToObject(root, "http_status", http_code);
    cJSON_AddStringToObject(root, "msg", msg);
    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    esp_err_t rc = send_json_str(req, out ? out : "{}", ok ? 200 : 502);
    free(out);
    return rc;
}

static esp_err_t handle_cmd_scan(httpd_req_t *req)
{
    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    scan_side_t side = cfg ? (app_config_get(cfg), cfg->default_side) : SCAN_SIDE_FRONT;
    uint16_t dpi = cfg ? cfg->default_dpi : 300;
    scan_color_t color = cfg ? cfg->default_color : SCAN_COLOR_RGB;
    bool do_upload = cfg ? cfg->auto_upload : true;
    bool do_eject = cfg ? cfg->auto_eject : true;
    bool passthrough = cfg ? cfg->default_passthrough : false;
    uint32_t max_blocks = 400;
    bool has_raw_mode = false;
    gl843_scan_mode_t raw_mode = GL843_MODE_SIMPLEX_300_COLOR;
    free(cfg);

    if (req->content_len > 0) {
        touch_http();
        size_t len = 0;
        char *body = read_req_body(req, 1024, &len);
        if (body) {
            cJSON *root = cJSON_ParseWithLength(body, len);
            if (root) {
                cJSON *m = cJSON_GetObjectItemCaseSensitive(root, "mode");
                if (cJSON_IsNumber(m) && m->valueint >= 0 && m->valueint < GL843_MODE_COUNT) {
                    has_raw_mode = true;
                    raw_mode = (gl843_scan_mode_t)m->valueint;
                }
                cJSON *sd = cJSON_GetObjectItemCaseSensitive(root, "side");
                if (cJSON_IsString(sd) && sd->valuestring) {
                    if (strcmp(sd->valuestring, "back") == 0) side = SCAN_SIDE_BACK;
                    else if (strcmp(sd->valuestring, "duplex") == 0) side = SCAN_SIDE_DUPLEX;
                    else if (strcmp(sd->valuestring, "front") == 0) side = SCAN_SIDE_FRONT;
                }
                cJSON *dp = cJSON_GetObjectItemCaseSensitive(root, "dpi");
                if (cJSON_IsNumber(dp)) dpi = (dp->valueint >= 600) ? 600 : 300;
                cJSON *cl = cJSON_GetObjectItemCaseSensitive(root, "color");
                if (cJSON_IsString(cl) && cl->valuestring) {
                    if (strcmp(cl->valuestring, "gray") == 0) color = SCAN_COLOR_GRAY;
                    else if (strcmp(cl->valuestring, "bw") == 0) color = SCAN_COLOR_BW;
                    else if (strcmp(cl->valuestring, "color") == 0) color = SCAN_COLOR_RGB;
                }
                cJSON *mb = cJSON_GetObjectItemCaseSensitive(root, "max_blocks");
                if (cJSON_IsNumber(mb) && mb->valueint > 0) max_blocks = (uint32_t)mb->valueint;
                cJSON *ej = cJSON_GetObjectItemCaseSensitive(root, "eject");
                if (cJSON_IsBool(ej)) do_eject = cJSON_IsTrue(ej);
                cJSON *pt = cJSON_GetObjectItemCaseSensitive(root, "passthrough");
                if (cJSON_IsBool(pt)) passthrough = cJSON_IsTrue(pt);
                cJSON *up = cJSON_GetObjectItemCaseSensitive(root, "upload");
                if (cJSON_IsBool(up)) do_upload = cJSON_IsTrue(up);
                cJSON_Delete(root);
            }
            free(body);
        }
    }

    esp_err_t rc = has_raw_mode
        ? scanner_app_cmd_scan(raw_mode, max_blocks, do_eject, passthrough, do_upload)
        : scanner_app_cmd_scan_profile(side, dpi, color, max_blocks, do_eject, passthrough, do_upload);

    if (rc == ESP_ERR_INVALID_STATE) {
        return send_json_str(req, "{\"error\":\"scanner busy or disconnected\"}", 409);
    }
    if (rc != ESP_OK) {
        return send_json_str(req, "{\"error\":\"command queue failed\"}", 500);
    }
    return send_json_str(req, "{\"ok\":true,\"queued\":\"scan\"}", 200);
}

static esp_err_t handle_cmd_bite(httpd_req_t *req)
{
    esp_err_t rc = scanner_app_cmd_bite();
    return send_json_str(req, rc == ESP_OK ? "{\"ok\":true,\"queued\":\"bite\"}" : "{\"error\":\"busy\"}",
                         rc == ESP_OK ? 200 : 409);
}

static esp_err_t handle_cmd_eject(httpd_req_t *req)
{
    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    bool passthrough = cfg ? (app_config_get(cfg), cfg->default_passthrough) : false;
    free(cfg);

    uint32_t steps = 0;
    if (req->content_len > 0) {
        touch_http();
        size_t len = 0;
        char *body = read_req_body(req, 512, &len);
        if (body) {
            cJSON *root = cJSON_ParseWithLength(body, len);
            if (root) {
                cJSON *st = cJSON_GetObjectItemCaseSensitive(root, "steps");
                if (cJSON_IsNumber(st) && st->valueint >= 0) steps = (uint32_t)st->valueint;
                cJSON *pt = cJSON_GetObjectItemCaseSensitive(root, "passthrough");
                if (cJSON_IsBool(pt)) passthrough = cJSON_IsTrue(pt);
                cJSON_Delete(root);
            }
            free(body);
        }
    }
    esp_err_t rc = scanner_app_cmd_eject(steps, passthrough);
    return send_json_str(req, rc == ESP_OK ? "{\"ok\":true,\"queued\":\"eject\"}" : "{\"error\":\"busy\"}",
                         rc == ESP_OK ? 200 : 409);
}

static esp_err_t handle_cmd_stop(httpd_req_t *req)
{
    scanner_app_cmd_stop();
    return send_json_str(req, "{\"ok\":true}", 200);
}

static esp_err_t handle_last_scan(httpd_req_t *req)
{
    size_t len = 0;
    gl843_scan_mode_t mode = GL843_MODE_SIMPLEX_300_COLOR;
    const uint8_t *buf = scanner_app_get_snapshot(&len, &mode);
    if (!buf || len == 0) {
        return send_json_str(req, "{\"error\":\"no scan snapshot available\"}", 400);
    }

    const gl843_mode_profile_t *prof = gl843_get_mode_profile(mode);
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"d600_scan.bin\"");
    if (prof) {
        httpd_resp_set_hdr(req, "X-D600-Mode", prof->name);
    }

    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > 16384) chunk = 16384;
        esp_err_t rc = httpd_resp_send_chunk(req, (const char *)(buf + off), chunk);
        if (rc != ESP_OK) return rc;
        off += chunk;
    }
    return httpd_resp_send_chunk(req, NULL, 0);
}

static void reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(600));
    esp_restart();
}

static esp_err_t handle_get_logs(httpd_req_t *req)
{
    touch_http();
    char *buf = malloc(16384);
    if (!buf) return send_json_str(req, "{\"error\":\"oom\"}", 500);
    size_t n = scanner_app_copy_logs(buf, 16384);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    esp_err_t rc = httpd_resp_send(req, buf, (ssize_t)n);
    free(buf);
    return rc;
}

static esp_err_t handle_ota_post(httpd_req_t *req)
{
    if (req->content_len <= 0) {
        return send_json_str(req, "{\"error\":\"empty firmware\"}", 400);
    }

    const esp_partition_t *update_part = esp_ota_get_next_update_partition(NULL);
    if (!update_part) {
        return send_json_str(req, "{\"error\":\"no OTA partition\"}", 500);
    }

    ESP_LOGI(TAG, "OTA starting -> partition '%s' (offset 0x%" PRIx32 ", size %d bytes)",
             update_part->label, update_part->address, req->content_len);

    esp_ota_handle_t ota_hdl = 0;
    esp_err_t err = esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &ota_hdl);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_begin failed: %s", esp_err_to_name(err));
        return send_json_str(req, "{\"error\":\"esp_ota_begin failed\"}", 500);
    }

    char *buf = malloc(4096);
    if (!buf) {
        esp_ota_abort(ota_hdl);
        return send_json_str(req, "{\"error\":\"oom\"}", 500);
    }

    size_t remaining = (size_t)req->content_len;
    while (remaining > 0) {
        size_t want = (remaining > 4096) ? 4096 : remaining;
        int r = httpd_req_recv(req, buf, want);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            free(buf);
            esp_ota_abort(ota_hdl);
            return send_json_str(req, "{\"error\":\"ota recv failed\"}", 500);
        }
        err = esp_ota_write(ota_hdl, buf, (size_t)r);
        if (err != ESP_OK) {
            free(buf);
            esp_ota_abort(ota_hdl);
            return send_json_str(req, "{\"error\":\"esp_ota_write failed\"}", 500);
        }
        remaining -= (size_t)r;
    }
    free(buf);

    err = esp_ota_end(ota_hdl);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_end failed: %s", esp_err_to_name(err));
        return send_json_str(req, "{\"error\":\"esp_ota_end failed\"}", 500);
    }

    err = esp_ota_set_boot_partition(update_part);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_ota_set_boot_partition failed: %s", esp_err_to_name(err));
        return send_json_str(req, "{\"error\":\"set_boot_partition failed\"}", 500);
    }

    ESP_LOGI(TAG, "OTA complete! Rebooting into '%s'...", update_part->label);
    send_json_str(req, "{\"ok\":true,\"rebooting\":true}", 200);
    xTaskCreate(reboot_task, "ota_reboot", 2048, NULL, 5, NULL);
    return ESP_OK;
}

esp_err_t web_server_start(void)
{
    touch_http();
    if (s_srv != NULL) return ESP_OK;

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.max_uri_handlers = 14;
    cfg.recv_wait_timeout = 15;
    cfg.send_wait_timeout = 15;

    httpd_handle_t srv = NULL;
    esp_err_t err = httpd_start(&srv, &cfg);
    if (err != ESP_OK) return err;

    const httpd_uri_t uris[] = {
        { .uri = "/",                   .method = HTTP_GET,  .handler = handle_index },
        { .uri = "/api/status",         .method = HTTP_GET,  .handler = handle_get_status },
        { .uri = "/api/config",         .method = HTTP_GET,  .handler = handle_get_config },
        { .uri = "/api/config",         .method = HTTP_POST, .handler = handle_post_config },
        { .uri = "/api/config/reset",   .method = HTTP_POST, .handler = handle_reset_config },
        { .uri = "/api/test_connection",.method = HTTP_POST, .handler = handle_test_connection },
        { .uri = "/api/scan",           .method = HTTP_POST, .handler = handle_cmd_scan },
        { .uri = "/api/bite",           .method = HTTP_POST, .handler = handle_cmd_bite },
        { .uri = "/api/eject",          .method = HTTP_POST, .handler = handle_cmd_eject },
        { .uri = "/api/stop",           .method = HTTP_POST, .handler = handle_cmd_stop },
        { .uri = "/api/last_scan.bin",  .method = HTTP_GET,  .handler = handle_last_scan },
        { .uri = "/api/logs",           .method = HTTP_GET,  .handler = handle_get_logs },
        { .uri = "/api/ota",            .method = HTTP_POST, .handler = handle_ota_post },
    };

    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
    s_srv = srv;
    ESP_LOGI(TAG, "Web server started on port %u", cfg.server_port);
    return ESP_OK;
}

esp_err_t web_server_stop(void)
{
    if (!s_srv) return ESP_OK;
    esp_err_t err = httpd_stop(s_srv);
    if (err == ESP_OK) {
        s_srv = NULL;
        ESP_LOGI(TAG, "Web server stopped (Outbound-Only mode)");
    }
    return err;
}

bool web_server_is_running(void)
{
    return s_srv != NULL;
}

int64_t web_server_last_activity_us(void)
{
    return s_last_http_us;
}
