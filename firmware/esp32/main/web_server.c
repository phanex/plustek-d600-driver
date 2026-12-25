/*
 * web_server.c — Scan-to-Browser Web UI (client-side decoder, A6 edge-fit deskew/crop,
 * adaptive Auto-levels, 90° rotate, JPG/PNG save), /config settings page,
 * direct /api/scan_stream endpoint, REST API, and OTA updater.
 */

#include "web_server.h"
#include "app_config.h"
#include "gl843_sequences.h"
#include "ring_stream.h"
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

static const char COMMON_CSS[] =
":root{--bg:#26282a;--card:#313335;--bd:#4a4d4f;--tx:#e8e9ea;--mut:#a7abad;--pri:#2e86ab;--prih:#25708f;--ok:#4caf6d;--err:#e06c64;}"
"*{box-sizing:border-box}body{font-family:system-ui,-apple-system,'Segoe UI',sans-serif;background:var(--bg);color:var(--tx);margin:0;padding:10px;font-size:14px;}"
".app{max-width:720px;margin:0 auto;display:grid;gap:8px;}"
".hdr{display:flex;align-items:center;gap:10px;flex-wrap:wrap;}"
".hdr h1{margin:0;font-size:1rem;font-weight:600;white-space:nowrap;}"
".hdr-r{display:flex;gap:8px;align-items:center;margin-left:auto;}"
".pill{font-size:.8125rem;color:var(--mut);white-space:nowrap;}"
".pill::before{content:'';display:inline-block;width:8px;height:8px;border-radius:50%;background:#7d8285;margin-right:6px;}"
".pill.ready::before{background:var(--ok);}.pill.busy::before{background:var(--pri);}.pill.err::before{background:var(--err);}"
".card{background:var(--card);border:1px solid var(--bd);border-radius:4px;padding:10px;display:grid;gap:8px;}"
".lbl{font-size:.8rem;color:var(--mut);margin-bottom:3px;display:block;}"
".seg{display:grid;grid-auto-flow:column;grid-auto-columns:1fr;border:1px solid var(--bd);border-radius:4px;overflow:hidden;}"
".seg button{background:#2a2c2e;color:var(--mut);border:0;border-left:1px solid var(--bd);height:36px;padding:0 6px;font:inherit;cursor:pointer;}"
".seg button:first-child{border-left:0;}"
".seg button.act{background:#454a4d;color:var(--tx);font-weight:600;}"
".row2{display:grid;grid-template-columns:1fr 1fr;gap:8px;}"
".row3{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;}"
"@media(max-width:600px){.row2,.row3{grid-template-columns:1fr;}}"
".actions{display:flex;gap:8px;flex-wrap:wrap;align-items:center;}"
".btn{border:1px solid var(--bd);border-radius:4px;height:36px;padding:0 14px;font:inherit;cursor:pointer;color:var(--tx);background:#3a3d3f;text-decoration:none;display:inline-flex;align-items:center;justify-content:center;gap:6px;}"
".btn:hover{background:#44484a;}.btn.pri{background:var(--pri);border-color:var(--pri);color:#fff;font-weight:600;}"
".btn.pri:hover{background:var(--prih);}.btn.sec{background:#3a3d3f;}.btn.err{color:var(--err);border-color:#6e4542;background:transparent;}"
".btn.sm{padding:0 10px;}"
".btn.icon{width:28px;height:28px;padding:0;}"
".btn:disabled{opacity:.45;cursor:not-allowed;}"
".grow{flex:1;}"
"input,select{width:100%;height:36px;background:#2a2c2e;color:var(--tx);border:1px solid var(--bd);border-radius:4px;padding:0 9px;font:inherit;}"
"input[type=file]{padding:6px 9px;}"
".chk{display:flex;align-items:center;gap:7px;cursor:pointer;user-select:none;}.chk input{width:auto;height:auto;}"
".rng{display:flex;align-items:center;gap:8px;font-size:.8125rem;color:var(--mut);}"
".rng input[type=range]{flex:1;height:20px;padding:0;background:transparent;border:0;}"
".rng span{min-width:3.2em;text-align:right;color:var(--tx);font-variant-numeric:tabular-nums;}"
".sub{font-size:.8125rem;color:var(--mut);}"
".note{font-size:.85rem;color:var(--ok);}.note:empty{display:none;}.note.bad{color:var(--err);}"
".pgrid{display:grid;grid-template-columns:repeat(auto-fit,minmax(280px,1fr));gap:8px;}"
".cwrap{padding:0;background:transparent;border:0;display:flex;justify-content:center;align-items:flex-start;overflow:auto;max-height:60vh;}"
".cwrap canvas{max-width:100%;height:auto;}"
".chead{display:flex;gap:6px;align-items:center;flex-wrap:wrap;}"
".chead .cttl{display:flex;align-items:baseline;gap:6px;min-width:0;margin-right:auto;}"
".chead .sub{cursor:help;border-bottom:1px dotted var(--bd);white-space:nowrap;}"
".chead .btn,.chead select,.actbar .btn,.actbar select{height:30px;font-size:.8125rem;}"
".chead .btn.sm,.actbar .btn.sm{padding:0 9px;}"
".chead select{width:auto;padding:0 7px;}"
".actbar{display:flex;gap:6px;align-items:center;flex-wrap:wrap;}"
".actbar select{width:auto;margin-left:auto;padding:0 7px;}"
".sec-h{font-size:.85rem;font-weight:600;border-bottom:1px solid var(--bd);padding-bottom:4px;margin:0;}"
".hint{font-size:.8rem;color:var(--mut);margin:0;}"
".danger{border-top:1px solid #6e4542;padding-top:8px;display:grid;gap:8px;}"
"details{border-top:1px solid var(--bd);padding-top:8px;}summary{cursor:pointer;font-size:.84rem;color:var(--mut);font-weight:600;}"
".diag{font-size:.78rem;color:var(--mut);font-family:ui-monospace,monospace;line-height:1.5;}"
".leg{width:100%;border-collapse:collapse;font-size:.8rem;margin-top:6px;}"
".leg td{padding:4px 6px 4px 0;border-bottom:1px solid #3c3f41;vertical-align:top;}"
".leg tr:last-child td{border-bottom:0;}"
".leg td:first-child{white-space:nowrap;width:1%;}"
".dot{display:inline-block;width:9px;height:9px;border-radius:50%;margin-right:6px;vertical-align:middle;}"
".sdot{display:inline-block;width:7px;height:7px;border-radius:50%;background:#6f7477;}"
".sdot.ok{background:var(--ok);}";

static const char SCAN_HTML_HEAD[] =
"<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<link rel='icon' type='image/svg+xml' href='data:image/svg+xml,%3Csvg xmlns=%22http://www.w3.org/2000/svg%22 viewBox=%220 0 24 24%22%3E%3Cpath d=%22M6 8V3a1 1 0 0 1 1-1h10a1 1 0 0 1 1 1v5%22 fill=%22%23ffffff%22 stroke=%22%23111111%22 stroke-width=%222%22 stroke-linejoin=%22round%22/%3E%3Crect x=%222.5%22 y=%227.5%22 width=%2219%22 height=%229%22 rx=%222%22 fill=%22%233b9ec4%22 stroke=%22%23111111%22 stroke-width=%222%22/%3E%3Ccircle cx=%2217.8%22 cy=%2211.5%22 r=%221.2%22 fill=%22%23ffe066%22/%3E%3Crect x=%226%22 y=%2213.5%22 width=%2212%22 height=%228%22 rx=%221%22 fill=%22%23ffffff%22 stroke=%22%23111111%22 stroke-width=%222%22 stroke-linejoin=%22round%22/%3E%3Cpath d=%22M8.5 16.5h7M8.5 19h4.5%22 stroke=%22%23111111%22 stroke-width=%221.6%22 stroke-linecap=%22round%22/%3E%3C/svg%3E'>"
"<title>Plustek D600 — Scan</title><style>";

static const char SCAN_HTML_BODY[] =
"</style></head><body><div class='app'>"
"<div class='hdr'><h1>Plustek D600</h1><span class='sub' id='sub'>Connecting…</span>"
"<div class='hdr-r'><span class='pill' id='pill'>…</span>"
"<button class='btn sec icon' id='bmix' onclick='toggleMixer()' title='Exposure &amp; midtone' aria-label='Exposure &amp; midtone'>"
"<svg viewBox='0 0 24 24' width='15' height='15' fill='none' stroke='currentColor' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
"<line x1='4' y1='21' x2='4' y2='14'/><line x1='4' y1='10' x2='4' y2='3'/>"
"<line x1='12' y1='21' x2='12' y2='12'/><line x1='12' y1='8' x2='12' y2='3'/>"
"<line x1='20' y1='21' x2='20' y2='16'/><line x1='20' y1='12' x2='20' y2='3'/>"
"<line x1='1' y1='14' x2='7' y2='14'/><line x1='9' y1='8' x2='15' y2='8'/><line x1='17' y1='16' x2='23' y2='16'/>"
"</svg></button>"
"<a class='btn sec icon' href='/config' title='Settings' aria-label='Settings'>"
"<svg viewBox='0 0 24 24' width='15' height='15' fill='none' stroke='currentColor' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
"<circle cx='12' cy='12' r='3'/>"
"<path d='M19.4 15a1.65 1.65 0 0 0 .33 1.82l.06.06a2 2 0 1 1-2.83 2.83l-.06-.06a1.65 1.65 0 0 0-1.82-.33 1.65 1.65 0 0 0-1 1.51V21a2 2 0 1 1-4 0v-.09a1.65 1.65 0 0 0-1-1.51 1.65 1.65 0 0 0-1.82.33l-.06.06a2 2 0 1 1-2.83-2.83l.06-.06a1.65 1.65 0 0 0 .33-1.82 1.65 1.65 0 0 0-1.51-1H3a2 2 0 1 1 0-4h.09a1.65 1.65 0 0 0 1.51-1 1.65 1.65 0 0 0-.33-1.82l-.06-.06a2 2 0 1 1 2.83-2.83l.06.06a1.65 1.65 0 0 0 1.82.33H9a1.65 1.65 0 0 0 1-1.51V3a2 2 0 1 1 4 0v.09a1.65 1.65 0 0 0 1 1.51 1.65 1.65 0 0 0 1.82-.33l.06-.06a2 2 0 1 1 2.83 2.83l-.06.06a1.65 1.65 0 0 0-.33 1.82V9c.26.6.77 1.02 1.41 1.1H21a2 2 0 1 1 0 4h-.09c-.64.08-1.15.5-1.51 1.1z'/>"
"</svg></a></div></div>"

"<div class='card' id='mixer' style='display:none'>"
"<div class='row2'>"
"<label class='rng' title='Hardware CIS exposure (50–120%, applies on next scan; clamped below LPERIOD)'>Exposure <input type='range' id='opt_exp' min='50' max='120' step='1' value='100' oninput='onExp()'><span id='opt_eval'>100%</span></label>"
"<label class='rng' title='Photoshop-style midtone (1.00 = linear, >1 lighter; live preview + sidecar)'>Midtone <input type='range' id='opt_gamma' min='0.60' max='1.80' step='0.05' value='1.00' oninput='onGamma()'><span id='opt_gval'>1.00</span></label>"
"</div>"
"<div class='actions'>"
"<button class='btn sec sm' onclick='resetMix()'>Reset</button>"
"<button class='btn pri sm' onclick='saveMix()'>Save as default</button>"
"<span class='note' id='m_mix'></span>"
"</div></div>"

"<div class='card'>"
"<div class='row3'>"
"<div><label class='lbl'>Side</label><div class='seg' id='s_side'>"
"<button data-v='front' onclick='pick(\"side\",\"front\")'>Front</button>"
"<button data-v='back' onclick='pick(\"side\",\"back\")'>Back</button>"
"<button data-v='duplex' onclick='pick(\"side\",\"duplex\")'>Duplex</button></div></div>"
"<div><label class='lbl'>Resolution</label><div class='seg' id='s_dpi'>"
"<button data-v='300' onclick='pick(\"dpi\",300)'>300</button>"
"<button data-v='600' onclick='pick(\"dpi\",600)'>600</button></div></div>"
"<div><label class='lbl'>Color</label><div class='seg' id='s_color'>"
"<button data-v='color' onclick='pick(\"color\",\"color\")'>Color</button>"
"<button data-v='gray' onclick='pick(\"color\",\"gray\")'>Gray</button>"
"<button data-v='bw' onclick='pick(\"color\",\"bw\")'>B&amp;W</button></div></div></div>"

"<div class='actions'>"
"<label class='chk'><input type='checkbox' id='opt_crop' checked onchange='renderAll()'> Auto-crop</label>"
"<label class='chk'><input type='checkbox' id='opt_deskew' checked onchange='renderAll()'> Auto-deskew</label>"
"<label class='chk'><input type='checkbox' id='opt_enh' checked onchange='onEnhToggle()'> Auto-levels</label>"
"</div>"

"<div class='actions'>"
"<button class='btn pri grow' id='bstream' onclick='scanToBrowser()'>Scan</button>"
"<button class='btn sec' id='bserv' onclick='scanToServer()' disabled title='Checking server…'><span class='sdot' id='sdot'></span>Scan to server</button>"
"<button class='btn sec' id='beject' onclick='doEject()'>Eject</button>"
"<button class='btn err' id='bstop' style='display:none' onclick='doStop()'>Stop</button>"
"</div>"
"<div class='note' id='msg'></div>"
"</div>"

"<div id='results' class='pgrid' style='display:none'></div>"

"</div><script>"
"const sel={side:'front',dpi:300,color:'color'};"
"const MODES={0:{w:1240,blk:29760,d:0,g:0,dpi:300},1:{w:1240,blk:59520,d:1,g:0,dpi:300},2:{w:2480,blk:59520,d:0,g:0,dpi:600},"
"3:{w:1240,blk:9920,d:0,g:1,dpi:300},4:{w:1240,blk:19840,d:1,g:1,dpi:300},5:{w:2480,blk:119040,d:1,g:0,dpi:600},6:{w:2480,blk:39680,d:1,g:1,dpi:600}};"
"let pages=[];let scanAbort=null;"
"function setMsg(id,t,bad){const e=document.getElementById(id);e.textContent=t||'';e.className='note'+(bad?' bad':'');}"
"function pick(k,v){sel[k]=v;renderSeg();}"
"function renderSeg(){['side','dpi','color'].forEach(k=>{document.querySelectorAll('#s_'+k+' button').forEach(b=>b.classList.toggle('act',String(b.dataset.v)===String(sel[k])));});}"
"renderSeg();"

"function mirrorRow(rgba,w,h){const out=new Uint8ClampedArray(rgba.length);for(let y=0;y<h;y++){const ro=y*w*4;for(let x=0;x<w;x++){const s=ro+(w-1-x)*4,d=ro+x*4;out[d]=rgba[s];out[d+1]=rgba[s+1];out[d+2]=rgba[s+2];out[d+3]=rgba[s+3];}}return out;}"
"function decodeRaw(buf,modeId,wantSide,wantColor){"
"const m=MODES[modeId];if(!m)throw new Error('Unknown mode '+modeId);"
"const nBlk=Math.floor(buf.length/m.blk);if(nBlk<1)throw new Error('Empty scan ('+buf.length+' B)');"
"const h=nBlk*8,w=m.w,out=[];"
"const makePage=(name,rgba,pw,ph,mir)=>{const rx=mir?mirrorRow(rgba,pw,ph):rgba;"
"const rawCv=document.createElement('canvas');rawCv.width=pw;rawCv.height=ph;rawCv.getContext('2d').putImageData(new ImageData(rx,pw,ph),0,0);"
"return{name,rgba:rx,rawCv,w:pw,h:ph,dpi:m.dpi,wantColor,isGray:!!m.g,rot:0,fmt:'image/jpeg',angle:null,cv:null};};"
"if(!m.d&&!m.g){"
"const r=new Uint8ClampedArray(w*h*4);let s=0,d=0;"
"for(let i=0;i<w*h;i++){r[d++]=buf[s++];r[d++]=buf[s++];r[d++]=buf[s++];r[d++]=255;}"
"out.push(makePage('front',r,w,h,true));"
"}else if(!m.d&&m.g){"
"const r=new Uint8ClampedArray(w*h*4);let d=0;"
"for(let i=0;i<w*h;i++){const v=buf[i];r[d++]=v;r[d++]=v;r[d++]=v;r[d++]=255;}"
"out.push(makePage('front',r,w,h,true));"
"}else if(m.d&&!m.g){"
"const hl=w*3,ls=w*6;"
"const f=new Uint8ClampedArray(w*h*4),rr=new Uint8ClampedArray(w*h*4);"
"for(let y=0;y<h;y++){const base=y*ls;let d=y*w*4;"
"for(let x=0;x<w;x++){const a=base+x*3,b=base+hl+x*3;"
"f[d]=buf[a];f[d+1]=buf[b+1];f[d+2]=buf[a+2];f[d+3]=255;"
"rr[d]=buf[b];rr[d+1]=buf[a+1];rr[d+2]=buf[b+2];rr[d+3]=255;d+=4;}}"
"if(wantSide!=='back')out.push(makePage('front',f,w,h,true));"
"if(wantSide!=='front')out.push(makePage('rear',rr,w,h,false));"
"}else{"
"const ls=w*2,f=new Uint8ClampedArray(w*h*4),rr=new Uint8ClampedArray(w*h*4);"
"for(let y=0;y<h;y++){const base=y*ls;let d=y*w*4;"
"for(let x=0;x<w;x++){const vf=buf[base+x],vr=buf[base+w+x];"
"f[d]=f[d+1]=f[d+2]=vf;f[d+3]=255;rr[d]=rr[d+1]=rr[d+2]=vr;rr[d+3]=255;d+=4;}}"
"if(wantSide!=='back')out.push(makePage('front',f,w,h,true));"
"if(wantSide!=='front')out.push(makePage('rear',rr,w,h,false));"
"}"
"if(wantColor==='gray'){out.forEach(p=>{if(p.isGray)return;const a=p.rgba;for(let i=0;i<a.length;i+=4){const v=Math.round(0.299*a[i]+0.587*a[i+1]+0.114*a[i+2]);a[i]=a[i+1]=a[i+2]=v;}p.rawCv.getContext('2d').putImageData(new ImageData(a,p.w,p.h),0,0);});}"
"return out;}"

"function median(arr){if(!arr.length)return 0;const s=arr.slice().sort((a,b)=>a-b);const m=s.length>>1;return(s.length&1)?s[m]:(s[m-1]+s[m])*0.5;}"

"function estimatePaperSkew(rgba,w,h,thr=36){"
"const lum=(y,x)=>{const i=(y*w+x)*4;return 0.299*rgba[i]+0.587*rgba[i+1]+0.114*rgba[i+2];};"
"const rNeed=Math.max(2,Math.floor((w/4)*0.15));"
"let yTop=0,yBot=h-1;"
"const rowActive=y=>{let g=0;for(let x=0;x<w;x+=4)if(lum(y,x)>thr&&++g>=rNeed)return true;return false;};"
"while(yTop<h-1&&!rowActive(yTop))yTop++;"
"while(yBot>yTop&&!rowActive(yBot))yBot--;"
"const span=yBot-yTop;if(span<64)return 0;"
"const y0=Math.floor(yTop+span*0.10),y1=Math.floor(yTop+span*0.90);"
"const step=Math.max(1,Math.floor((y1-y0)/140));"
"const leftPts=[],rightPts=[];"
"for(let y=y0;y<=y1;y+=step){"
"let lx=-1,rx=-1;"
"for(let x=0;x<w-3;x++){if(lum(y,x)>thr&&lum(y,x+1)>thr&&lum(y,x+2)>thr){lx=x;break;}}"
"for(let x=w-1;x>=3;x--){if(lum(y,x)>thr&&lum(y,x-1)>thr&&lum(y,x-2)>thr){rx=x;break;}}"
"if(lx>4&&rx>lx+40&&lx<w*0.85)leftPts.push([y,lx]);"
"if(rx<w-5&&rx>lx+40&&rx>w*0.15)rightPts.push([y,rx]);}"
"const edgeAngles=pts=>{if(pts.length<12)return[];"
"const stride=Math.max(1,Math.floor(pts.length/60));const sp=[];"
"for(let i=0;i<pts.length;i+=stride)sp.push(pts[i]);"
"const minDy=span*0.18,slopes=[];"
"for(let i=0;i<sp.length;i++){for(let j=i+1;j<sp.length;j++){"
"const dy=sp[j][0]-sp[i][0];if(dy<minDy)continue;"
"const ang=Math.atan2(sp[j][1]-sp[i][1],dy)*180/Math.PI;"
"if(Math.abs(ang)<=10.0)slopes.push(ang);}}return slopes;};"
"const lAng=edgeAngles(leftPts),rAng=edgeAngles(rightPts),cand=[];"
"if(lAng.length>=20)cand.push(median(lAng));"
"if(rAng.length>=20)cand.push(median(rAng));"
"if(!cand.length)return 0;"
"const finalDeg=median(cand);"
"return Math.abs(finalDeg)>=0.15?finalDeg:0;}"

"function findAutoCrop(rgba,w,h,thr=64){"
"const lum=i=>0.299*rgba[i]+0.587*rgba[i+1]+0.114*rgba[i+2];"
"let top=0,bot=h-1,left=0,right=w-1;"
"const rNeed0=Math.max(2,Math.floor((w/4)*0.12));"
"const rowFrac=(y,x0,x1)=>{let g=0,t=0,o=y*w*4;for(let x=x0;x<=x1;x+=4){t++;if(lum(o+x*4)>thr)g++;}return t?g/t:0;};"
"const colFrac=(x,y0,y1)=>{let g=0,t=0;for(let y=y0;y<=y1;y+=4){t++;if(lum((y*w+x)*4)>thr)g++;}return t?g/t:0;};"
"while(top<h-1&&rowFrac(top,0,w-1)*(w/4)<rNeed0)top++;"
"while(bot>top&&rowFrac(bot,0,w-1)*(w/4)<rNeed0)bot--;"
"if(bot-top<32)return{x:0,y:0,w,h};"
"while(left<w-1&&colFrac(left,top,bot)<0.55)left++;"
"while(right>left&&colFrac(right,top,bot)<0.55)right--;"
"if(right-left<32)return{x:0,y:0,w,h};"
"while(top<bot&&rowFrac(top,left,right)<0.55)top++;"
"while(bot>top&&rowFrac(bot,left,right)<0.55)bot--;"
"top=Math.min(bot,top+2);bot=Math.max(top,bot-2);left=Math.min(right,left+2);right=Math.max(left,right-2);"
"if(bot-top<32||right-left<32)return{x:0,y:0,w,h};"
"return{x:left,y:top,w:right-left+1,h:bot-top+1};}"

"function enhanceLevelsCanvas(srcCv,modeColor,gamma){"
"const g=Math.max(0.5,Math.min(2.5,Number(gamma)||1.0)),invG=1.0/g;"
"const w=srcCv.width,h=srcCv.height,n=w*h;"
"const id=srcCv.getContext('2d').getImageData(0,0,w,h),rgba=id.data;"
"const lum=new Uint8Array(n);"
"for(let i=0,j=0;i<n;i++,j+=4)lum[i]=Math.round(0.299*rgba[j]+0.587*rgba[j+1]+0.114*rgba[j+2]);"
"const hist=new Uint32Array(256);"
"const mx=Math.floor(w*0.02),my=Math.floor(h*0.02);"
"for(let y=my;y<h-my;y++){const ro=y*w;for(let x=mx;x<w-mx;x++)hist[lum[ro+x]]++;}"
"const sm=new Float32Array(256);"
"for(let i=0;i<256;i++){let s=0,c=0;for(let k=-2;k<=2;k++){const j=i+k;if(j>=0&&j<256){s+=hist[j];c++;}}sm[i]=s/c;}"
"let paperPeak=220,paperCnt=0;"
"for(let i=120;i<=254;i++){if(sm[i]>paperCnt){paperCnt=sm[i];paperPeak=i;}}"
"let wp=paperPeak;const wpFloor=Math.max(120,paperPeak-35);"
"for(let i=paperPeak;i>=wpFloor;i--){wp=i;if(sm[i]<=paperCnt*0.35)break;}"
"wp=Math.round(wp*0.4+paperPeak*0.6);"
"let inkPeak=35,inkCnt=0;"
"for(let i=15;i<=110;i++){if(sm[i]>inkCnt){inkCnt=sm[i];inkPeak=i;}}"
"let bp=8;"
"if(inkCnt>0){let mv=Infinity,mi=8;for(let i=4;i<inkPeak;i++){if(sm[i]<mv){mv=sm[i];mi=i;}}bp=mi;}"
"bp=Math.max(0,Math.min(wp-40,bp));"
"const span=Math.max(40,wp-bp),lut=new Uint8Array(256);"
"for(let i=0;i<256;i++){const t=(i-bp)/span;lut[i]=t<=0?0:(t>=1?255:Math.round(Math.pow(t,invG)*255));}"
"for(let i=0,j=0;i<n;i++,j+=4){"
"const nl=lut[lum[i]];"
"if(modeColor==='bw'){const v=nl>=175?255:0;rgba[j]=rgba[j+1]=rgba[j+2]=v;}"
"else if(modeColor==='gray'){rgba[j]=rgba[j+1]=rgba[j+2]=nl;}"
"else{const k=nl/Math.max(1,lum[i]);"
"rgba[j]=Math.min(255,Math.max(0,Math.round(rgba[j]*k)));"
"rgba[j+1]=Math.min(255,Math.max(0,Math.round(rgba[j+1]*k)));"
"rgba[j+2]=Math.min(255,Math.max(0,Math.round(rgba[j+2]*k)));}"
"rgba[j+3]=255;}"
"const out=document.createElement('canvas');out.width=w;out.height=h;"
"out.getContext('2d').putImageData(id,0,0);"
"out._lvl={bp,wp,g};"
"return out;}"

"function renderPage(idx){"
"const p=pages[idx];if(!p)return;"
"const doCrop=document.getElementById('opt_crop').checked;"
"const doDesk=document.getElementById('opt_deskew').checked;"
"const doEnh=document.getElementById('opt_enh').checked;"
"const gamma=parseFloat(document.getElementById('opt_gamma').value)||1.0;"
"const modeColor=p.wantColor==='bw'?'bw':(p.isGray?'gray':p.wantColor);"
"if(p.angle===null)p.angle=estimatePaperSkew(p.rgba,p.w,p.h);"
"const desk=doDesk?p.angle:0;"
"let rCv=p.rawCv,rw=p.w,rh=p.h,rRgba=p.rgba;"
"if(desk!==0){"
"const rad=desk*Math.PI/180,cs=Math.abs(Math.cos(rad)),sn=Math.abs(Math.sin(rad));"
"rw=Math.ceil(p.w*cs+p.h*sn);rh=Math.ceil(p.w*sn+p.h*cs);"
"rCv=document.createElement('canvas');rCv.width=rw;rCv.height=rh;"
"const rCtx=rCv.getContext('2d');rCtx.fillStyle='#000';rCtx.fillRect(0,0,rw,rh);"
"rCtx.translate(rw/2,rh/2);rCtx.rotate(rad);rCtx.drawImage(p.rawCv,-p.w/2,-p.h/2);"
"if(doCrop)rRgba=rCtx.getImageData(0,0,rw,rh).data;}"
"const bx=doCrop?findAutoCrop(rRgba,rw,rh,64):{x:0,y:0,w:rw,h:rh};"
"const cCv=document.createElement('canvas');cCv.width=bx.w;cCv.height=bx.h;"
"cCv.getContext('2d').drawImage(rCv,bx.x,bx.y,bx.w,bx.h,0,0,bx.w,bx.h);"
"let fin=cCv;"
"if(doEnh){fin=enhanceLevelsCanvas(cCv,modeColor,gamma);}"
"else if(modeColor==='bw'){"
"const fCtx=cCv.getContext('2d'),fid=fCtx.getImageData(0,0,cCv.width,cCv.height),a=fid.data;"
"for(let k=0;k<a.length;k+=4){const v=(0.299*a[k]+0.587*a[k+1]+0.114*a[k+2])>=140?255:0;a[k]=a[k+1]=a[k+2]=v;}fCtx.putImageData(fid,0,0);}"
"const cv=p.cv,rot=p.rot,swap=(rot===90||rot===270);"
"cv.width=swap?fin.height:fin.width;cv.height=swap?fin.width:fin.height;"
"const ctx=cv.getContext('2d');ctx.save();ctx.translate(cv.width/2,cv.height/2);"
"ctx.rotate(rot*Math.PI/180);ctx.drawImage(fin,-fin.width/2,-fin.height/2);ctx.restore();"
"const info=document.getElementById('pi_'+idx);"
"if(info){info.textContent=cv.width+'×'+cv.height+' px'+(rot?(' · '+rot+'°'):'');"
"const dpi=p.dpi||300,mmW=(cv.width/dpi*25.4).toFixed(1),mmH=(cv.height/dpi*25.4).toFixed(1);"
"const tips=['Dimensions: '+cv.width+' × '+cv.height+' px ('+mmW+' × '+mmH+' mm at '+dpi+' DPI)'];"
"if(desk)tips.push('Deskew correction: '+desk.toFixed(2)+'°');"
"if(fin._lvl)tips.push('Auto-levels: black point '+fin._lvl.bp+', white point '+fin._lvl.wp+', midtone '+fin._lvl.g.toFixed(2));"
"if(rot)tips.push('Manual rotation: '+rot+'°');"
"info.title=tips.join('\\n');}}"

"function renderAll(){pages.forEach((_,i)=>renderPage(i));}"
"function toggleMixer(){const m=document.getElementById('mixer');m.style.display=m.style.display==='none'?'grid':'none';}"
"function onExp(){document.getElementById('opt_eval').textContent=(parseInt(document.getElementById('opt_exp').value,10)||100)+'%';}"
"function onGamma(){document.getElementById('opt_gval').textContent=(parseFloat(document.getElementById('opt_gamma').value)||1.0).toFixed(2);renderAll();}"
"function onEnhToggle(){document.getElementById('opt_gamma').disabled=!document.getElementById('opt_enh').checked;renderAll();}"
"function resetMix(){document.getElementById('opt_exp').value=100;document.getElementById('opt_gamma').value='1.00';onExp();onGamma();setMsg('m_mix','Reset (unsaved)');}"
"async function saveMix(){const b={exp_pct:parseInt(document.getElementById('opt_exp').value,10)||100,doc_gamma:parseFloat(document.getElementById('opt_gamma').value)||1.0};"
"const r=await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(b)});"
"setMsg('m_mix',r.ok?'Saved as default':'Save failed',!r.ok);}"
"(async()=>{try{const c=await(await fetch('/api/config')).json();const g=(c.doc_gamma||1.0),e=(c.exp_pct||100);"
"document.getElementById('opt_exp').value=e;document.getElementById('opt_eval').textContent=e+'%';"
"document.getElementById('opt_gamma').value=g.toFixed(2);document.getElementById('opt_gval').textContent=g.toFixed(2);}catch(e){}})();"
"function rotPage(i){pages[i].rot=(pages[i].rot+90)%360;renderPage(i);}"
"function setFmt(i,v){pages[i].fmt=v;document.querySelectorAll('[data-fmt=\"'+i+'\"]').forEach(el=>{el.value=v;});}"
"function savePage(i){const p=pages[i],ext=p.fmt==='image/png'?'png':'jpg';"
"p.cv.toBlob(b=>{const a=document.createElement('a');a.href=URL.createObjectURL(b);"
"a.download='d600_'+p.name+'_'+Date.now()+'.'+ext;a.click();setTimeout(()=>URL.revokeObjectURL(a.href),3000);},p.fmt,0.92);}"

"function actionBarHTML(i){"
"return `<div class='actbar'>`"
"+`<button class='btn sec sm' title='Rotate 90°' onclick='rotPage(${i})'>&#8635; 90°</button>`"
"+`<select data-fmt='${i}' onchange='setFmt(${i},this.value)'>`"
"+`<option value='image/jpeg'>JPEG (92%)</option><option value='image/png'>PNG</option></select>`"
"+`<button class='btn pri sm' onclick='savePage(${i})'>Save</button></div>`;}"

"function buildResultUI(){"
"const box=document.getElementById('results');box.innerHTML='';"
"if(!pages.length){box.style.display='none';return;}"
"box.style.display='grid';"
"pages.forEach((p,i)=>{"
"const c=document.createElement('div');c.className='card';"
"const ttl=p.name==='front'?'Front':'Rear';"
"c.innerHTML=`<div class='chead'><div class='cttl'><strong>${ttl}</strong><span class='sub' id='pi_${i}'></span></div>`"
"+`<button class='btn sec sm' title='Rotate 90°' onclick='rotPage(${i})'>&#8635; 90°</button>`"
"+`<select data-fmt='${i}' onchange='setFmt(${i},this.value)'>`"
"+`<option value='image/jpeg'>JPEG (92%)</option><option value='image/png'>PNG</option></select>`"
"+`<button class='btn pri sm' onclick='savePage(${i})'>Save</button></div>`"
"+`<div class='cwrap'><canvas id='cv_${i}'></canvas></div>`"
"+actionBarHTML(i);"
"box.appendChild(c);p.cv=document.getElementById('cv_'+i);renderPage(i);});}"

"async function scanToBrowser(){"
"setMsg('msg','Scanning…');document.getElementById('bstream').disabled=true;document.getElementById('bstop').style.display='inline-flex';"
"scanAbort=new AbortController();"
"try{"
"const res=await fetch('/api/scan_stream',{method:'POST',headers:{'Content-Type':'application/json'},signal:scanAbort.signal,"
"body:JSON.stringify({side:sel.side,dpi:sel.dpi,color:sel.color,eject:true,passthrough:true,exp_pct:parseInt(document.getElementById('opt_exp').value,10)||100})});"
"if(!res.ok){const txt=await res.text();throw new Error(txt||('HTTP '+res.status));}"
"const modeId=Number(res.headers.get('X-D600-Mode-Id')||0);"
"const reader=res.body.getReader();const chunks=[];let total=0;"
"while(true){const{done,value}=await reader.read();if(done)break;chunks.push(value);total+=value.length;"
"setMsg('msg','Scanning… '+(total/1048576).toFixed(1)+' MB');}"
"const raw=new Uint8Array(total);let off=0;for(const ch of chunks){raw.set(ch,off);off+=ch.length;}"
"setMsg('msg','Processing…');"
"await new Promise(r=>setTimeout(r,20));"
"pages=decodeRaw(raw,modeId,sel.side,sel.color);buildResultUI();"
"setMsg('msg','');"
"}catch(e){setMsg('msg','Scan failed: '+(e.message||e),true);}"
"finally{document.getElementById('bstream').disabled=false;document.getElementById('bstop').style.display='none';scanAbort=null;refresh();}}"

"async function scanToServer(){"
"setMsg('msg','Scanning to server…');"
"const r=await fetch('/api/scan',{method:'POST',headers:{'Content-Type':'application/json'},"
"body:JSON.stringify({side:sel.side,dpi:sel.dpi,color:sel.color,eject:true,passthrough:true,upload:true,exp_pct:parseInt(document.getElementById('opt_exp').value,10)||100})});"
"const d=await r.json();setMsg('msg',r.ok?'':(d.error||'Scanner is busy'),!r.ok);refresh();}"

"async function doEject(){await fetch('/api/eject',{method:'POST',headers:{'Content-Type':'application/json'},body:'{\"passthrough\":true}'});setMsg('msg','');}"
"async function doStop(){if(scanAbort)scanAbort.abort();await fetch('/api/stop',{method:'POST'});setMsg('msg','');}"

"async function refresh(){try{const s=await(await fetch('/api/status')).json();"
"const p=document.getElementById('pill'),busy=['SCANNING','UPLOADING','BITING','EJECTING'].includes(s.state);"
"const lbl={DISCONNECTED:'No scanner',IDLE_EMPTY:'Insert paper',BITING:'Loading…',PAPER_CLAMPED:'Paper loaded',SCANNING:'Scanning…',UPLOADING:'Uploading…',EJECTING:'Ejecting…',ERROR:'Error'}[s.state]||s.state;"
"p.textContent=lbl;p.className='pill '+(s.state==='PAPER_CLAMPED'?'ready':(busy?'busy':(s.state==='ERROR'?'err':'')));"
"const host=(s.hostname||'d600-scanner')+'.local';"
"document.getElementById('sub').textContent=s.sta_connected?(host+' · '+s.sta_ip):('AP '+s.ap_ip);"
"const bs=document.getElementById('bserv'),sd=document.getElementById('sdot');"
"bs.disabled=!s.server_ok;bs.title=s.server_ok?'Send scan to server':'Server unreachable';"
"sd.className='sdot'+(s.server_ok?' ok':'');"
"}catch(e){}}"
"setInterval(refresh,2000);refresh();"
"</script></body></html>";

static const char CONFIG_HTML_HEAD[] =
"<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<link rel='icon' type='image/svg+xml' href='data:image/svg+xml,%3Csvg xmlns=%22http://www.w3.org/2000/svg%22 viewBox=%220 0 24 24%22%3E%3Cpath d=%22M6 8V3a1 1 0 0 1 1-1h10a1 1 0 0 1 1 1v5%22 fill=%22%23ffffff%22 stroke=%22%23111111%22 stroke-width=%222%22 stroke-linejoin=%22round%22/%3E%3Crect x=%222.5%22 y=%227.5%22 width=%2219%22 height=%229%22 rx=%222%22 fill=%22%233b9ec4%22 stroke=%22%23111111%22 stroke-width=%222%22/%3E%3Ccircle cx=%2217.8%22 cy=%2211.5%22 r=%221.2%22 fill=%22%23ffe066%22/%3E%3Crect x=%226%22 y=%2213.5%22 width=%2212%22 height=%228%22 rx=%221%22 fill=%22%23ffffff%22 stroke=%22%23111111%22 stroke-width=%222%22 stroke-linejoin=%22round%22/%3E%3Cpath d=%22M8.5 16.5h7M8.5 19h4.5%22 stroke=%22%23111111%22 stroke-width=%221.6%22 stroke-linecap=%22round%22/%3E%3C/svg%3E'>"
"<title>Plustek D600 — Config</title><style>";

static const char CONFIG_HTML_BODY[] =
"</style></head><body><div class='app'>"
"<div class='hdr'><h1>Settings</h1><span class='sub' id='csub'>Plustek D600</span>"
"<div class='hdr-r'><a class='btn sec sm' href='/'>&larr; Scan</a></div></div>"

"<div class='card'><h2 class='sec-h'>Network</h2>"
"<div class='row2'><div><label class='lbl'>Wi-Fi network (SSID)</label><input id='wifi_ssid'></div>"
"<div><label class='lbl'>Wi-Fi password <span id='wps'></span></label><input type='password' id='wifi_pass' placeholder='Leave blank to keep the saved password'></div></div>"
"<div><label class='lbl'>Hostname</label><input id='hostname'></div>"
"</div>"
"<div class='card'><h2 class='sec-h'>Server</h2>"
"<div class='row2'><div><label class='lbl'>Server URL</label><input id='upload_url' placeholder='https://scan.example.com'></div>"
"<div><label class='lbl'>Token <span id='ats'></span></label><input type='password' id='auth_token' placeholder='Leave blank to keep'></div></div>"
"<div class='actions'>"
"<label class='chk'><input type='checkbox' id='auto_upload'> Upload automatically after a button scan</label>"
"<label class='chk'><input type='checkbox' id='auto_eject'> Eject paper after scanning</label>"
"</div>"
"<div class='row2'><div><label class='lbl'>Exposure % (50–200, 100 = default)</label><input type='number' id='exp_pct' min='50' max='200' step='1'></div>"
"<div><label class='lbl'>Document midtone / gamma (0.50–2.00, 1.00 = linear)</label><input type='number' id='doc_gamma' min='0.50' max='2.00' step='0.05'></div></div>"
"<div class='actions'><button class='btn sec sm' onclick='resetTone()'>Reset exposure &amp; midtone</button></div>"
"</div>"
"<div class='card'><h2 class='sec-h'>Button</h2>"
"<div class='row3'>"
"<div><label class='lbl'>Button press window (ms)</label><input type='number' id='btn_window_ms' min='200' max='1500'></div>"
"<div><label class='lbl'>Idle reminder (minutes, 0 = off)</label><input type='number' id='idle_remind_min' min='0' max='1440'></div>"
"<div><label class='lbl'>Settings timeout (minutes)</label><input type='number' id='admin_timeout_min' min='1' max='120'></div>"
"</div>"
"<details><summary>Button actions</summary><div style='display:grid;gap:8px;margin-top:8px'>"
"<div class='row3'><div><label class='lbl'>Single press</label><select id='b1_act'><option value='scan'>Scan</option><option value='eject'>Eject</option><option value='none'>Off</option></select></div>"
"<div><label class='lbl'>Side / resolution</label><select id='b1_sd'><option value='front|300'>Front 300</option><option value='front|600'>Front 600</option><option value='duplex|300'>Duplex 300</option><option value='duplex|600'>Duplex 600</option></select></div>"
"<div><label class='lbl'>Color</label><select id='b1_c'><option value='color'>Color</option><option value='gray'>Gray</option><option value='bw'>B&amp;W</option></select></div></div>"
"<div class='row3'><div><label class='lbl'>Double press</label><select id='b2_act'><option value='scan'>Scan</option><option value='eject'>Eject</option><option value='none'>Off</option></select></div>"
"<div><label class='lbl'>Side / resolution</label><select id='b2_sd'><option value='front|300'>Front 300</option><option value='front|600'>Front 600</option><option value='duplex|300'>Duplex 300</option><option value='duplex|600'>Duplex 600</option></select></div>"
"<div><label class='lbl'>Color</label><select id='b2_c'><option value='color'>Color</option><option value='gray'>Gray</option><option value='bw'>B&amp;W</option></select></div></div>"
"<div class='row3'><div><label class='lbl'>Triple press</label><select id='b3_act'><option value='eject'>Eject</option><option value='scan'>Scan</option><option value='wifi_ap'>Setup AP</option><option value='none'>Off</option></select></div>"
"<div><label class='lbl'>Side / resolution</label><select id='b3_sd'><option value='front|300'>Front 300</option><option value='front|600'>Front 600</option><option value='duplex|300'>Duplex 300</option><option value='duplex|600'>Duplex 600</option></select></div>"
"<div><label class='lbl'>Color</label><select id='b3_c'><option value='color'>Color</option><option value='gray'>Gray</option><option value='bw'>B&amp;W</option></select></div></div>"
"</div></details></div>"
"<div class='card'><h2 class='sec-h'>Advanced</h2>"
"<label class='chk'><input type='checkbox' id='outbound_only'> Disable web interface after startup</label>"
"<p class='hint'>When enabled, the web interface turns off after startup. Hold BOOT 3 s to start it (with Setup AP). Holding BOOT while powering on enters ROM download mode.</p>"
"<div class='actions'>"
"<button class='btn pri grow' onclick='saveCfg()'>Save settings</button>"
"<button class='btn sec' onclick='testConn()'>Test server connection</button>"
"</div><div class='note' id='m_cfg'></div>"
"<div class='danger'><h2 class='sec-h' style='border:0;padding:0'>Factory reset</h2>"
"<p class='hint'>Erases all settings, including Wi-Fi and the upload token.</p>"
"<div class='actions'><button class='btn err sm' onclick='resetCfg()'>Reset all settings</button></div></div></div>"

"<div class='card'><h2 class='sec-h'>Firmware</h2>"
"<div><label class='lbl'>Firmware update (.bin)</label></div>"
"<div class='actions'><input type='file' id='ota_file' accept='.bin' class='grow'>"
"<button class='btn sec' onclick='doOta()'>Upload and reboot</button></div>"
"<div class='note' id='m_ota'></div>"
"<div class='diag' id='diag'></div></div>"

"<div class='card'><h2 class='sec-h'>LED &amp; button guide</h2>"
"<table class='leg'>"
"<tr><td><span class='dot' style='background:#b0b0b0'></span>White solid</td><td>Ready, server unreachable (web scan works)</td></tr>"
"<tr><td><span class='dot' style='background:#22dc30'></span>Green solid</td><td>Ready, server connected</td></tr>"
"<tr><td><span class='dot' style='background:#1478ff'></span>Blue pulse</td><td>Scanning or uploading &mdash; do not power off</td></tr>"
"<tr><td><span class='dot' style='background:#a626ff'></span>Purple pulse</td><td>Setup AP active</td></tr>"
"<tr><td><span class='dot' style='background:#ff2e2e'></span>Red 2&times; blink</td><td>No USB scanner, Wi-Fi lost, or hardware error</td></tr>"
"<tr><td><span class='dot' style='background:linear-gradient(90deg,#22dc30,#eee)'></span>Green &harr; white</td><td>Idle reminder &mdash; turn scanner off</td></tr>"
"<tr><td><span class='dot' style='background:#1478ff'></span>2&times; blue blink</td><td>Paper clamped</td></tr>"
"<tr><td><span class='dot' style='background:#ffc800'></span>1&times; yellow blink</td><td>Paper removed</td></tr>"
"<tr><td><span class='dot' style='background:#22dc30'></span>3&times; fast green</td><td>Scan &amp; upload succeeded</td></tr>"
"<tr><td><span class='dot' style='background:#ff2e2e'></span>3&times; fast red</td><td>Scan or upload failed</td></tr>"
"<tr><td><span class='dot' style='background:#fff'></span>White flash / 1&ndash;3&times;</td><td>Scanner button press registered (amber if no paper)</td></tr>"
"</table>"
"<table class='leg' style='margin-top:4px'>"
"<tr><td><strong>Scanner button</strong></td><td>1&times; / 2&times; / 3&times; runs the actions above when paper is loaded</td></tr>"
"<tr><td><strong>BOOT short (paper)</strong></td><td>Triggers the double-press action</td></tr>"
"<tr><td><strong>BOOT hold 3 s</strong></td><td>Fast purple blink &mdash; starts web interface + Setup AP</td></tr>"
"<tr><td><strong>BOOT hold 10 s</strong></td><td>Rapid red blink &mdash; factory reset and reboot</td></tr>"
"<tr><td><strong>RESET</strong></td><td>Hardware reboot (hold BOOT at power-on for USB download mode)</td></tr>"
"</table></div>"
"</div><script>"
"function sm(id,t,b){const e=document.getElementById(id);e.textContent=t||'';e.className='note'+(b?' bad':'');}"
"function sr(p,r){if(!r)return;document.getElementById(p+'_act').value=r.action||'none';document.getElementById(p+'_sd').value=(r.side||'front')+'|'+(r.dpi||300);document.getElementById(p+'_c').value=r.color||'color';}"
"function gr(p){const[s,d]=document.getElementById(p+'_sd').value.split('|');return{action:document.getElementById(p+'_act').value,side:s,dpi:+d,color:document.getElementById(p+'_c').value,passthrough:true};}"
"async function load(){const c=await(await fetch('/api/config')).json();"
"['wifi_ssid','hostname','upload_url'].forEach(k=>document.getElementById(k).value=c[k]||'');"
"document.getElementById('wps').textContent=c.wifi_pass_set?'· saved':'';"
"document.getElementById('ats').textContent=c.auth_token_set?'· saved':'';"
"['auto_upload','auto_eject','outbound_only'].forEach(k=>document.getElementById(k).checked=!!c[k]);"
"document.getElementById('btn_window_ms').value=c.btn_window_ms||500;"
"document.getElementById('idle_remind_min').value=c.idle_remind_min??15;"
"document.getElementById('admin_timeout_min').value=c.admin_timeout_min||10;"
"document.getElementById('doc_gamma').value=(c.doc_gamma??1.0).toFixed(2);"
"document.getElementById('exp_pct').value=c.exp_pct||100;"
"sr('b1',c.btn_single);sr('b2',c.btn_double);sr('b3',c.btn_triple);"
"const s=await(await fetch('/api/status')).json();"
"const host=(s.hostname||'d600-scanner')+'.local';"
"document.getElementById('diag').textContent='FW '+s.app_version+' ('+s.running_part+') · PSRAM free '+Math.round(s.psram_free/1024)+' KB · Heap '+Math.round(s.heap_free/1024)+' KB · '+(s.sta_connected?(host+' · '+s.sta_ip):('AP '+s.ap_ip));}"
"async function saveCfg(){const b={wifi_ssid:document.getElementById('wifi_ssid').value,wifi_pass:document.getElementById('wifi_pass').value,"
"hostname:document.getElementById('hostname').value,upload_url:document.getElementById('upload_url').value,"
"auth_token:document.getElementById('auth_token').value,"
"auto_upload:document.getElementById('auto_upload').checked,auto_eject:document.getElementById('auto_eject').checked,"
"outbound_only:document.getElementById('outbound_only').checked,"
"btn_window_ms:+document.getElementById('btn_window_ms').value,idle_remind_min:+document.getElementById('idle_remind_min').value,"
"admin_timeout_min:+document.getElementById('admin_timeout_min').value,doc_gamma:parseFloat(document.getElementById('doc_gamma').value)||1.0,exp_pct:parseInt(document.getElementById('exp_pct').value,10)||100,default_passthrough:true,"
"btn_single:gr('b1'),btn_double:gr('b2'),btn_triple:gr('b3')};"
"const r=await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(b)});"
"sm('m_cfg',r.ok?'Settings saved':'Could not save settings',!r.ok);if(r.ok)load();}"
"async function resetTone(){document.getElementById('exp_pct').value=100;document.getElementById('doc_gamma').value='1.00';"
"const r=await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({exp_pct:100,doc_gamma:1.0})});"
"sm('m_cfg',r.ok?'Exposure & midtone reset to defaults':'Reset failed',!r.ok);}"
"async function testConn(){sm('m_cfg','Testing…');const r=await fetch('/api/test_connection',{method:'POST'});const d=await r.json();sm('m_cfg',d.msg||('HTTP '+d.http_status),!d.ok);}"
"async function resetCfg(){if(!confirm('Reset all settings? Wi-Fi and token will be erased.'))return;const r=await fetch('/api/config/reset',{method:'POST'});sm('m_cfg',r.ok?'Settings reset':'Reset failed',!r.ok);if(r.ok)load();}"
"function doOta(){const f=document.getElementById('ota_file').files[0];if(!f){sm('m_ota','Select a .bin file first',true);return;}"
"const x=new XMLHttpRequest();x.open('POST','/api/ota');"
"x.upload.onprogress=e=>{if(e.lengthComputable)sm('m_ota','Uploading '+Math.round(e.loaded*100/e.total)+'%…');};"
"x.onload=()=>{if(x.status>=200&&x.status<300)sm('m_ota','Update installed — rebooting…');else sm('m_ota','Update failed (HTTP '+x.status+'): '+x.responseText,true);};"
"x.onerror=()=>sm('m_ota','Update failed',true);x.send(f);}"
"load();</script></body></html>";

static esp_err_t send_json_str(httpd_req_t *req, const char *json, int status_code)
{
    if (status_code == 400) httpd_resp_set_status(req, "400 Bad Request");
    else if (status_code == 500) httpd_resp_set_status(req, "500 Internal Server Error");
    else if (status_code == 502) httpd_resp_set_status(req, "502 Bad Gateway");
    else if (status_code == 409) httpd_resp_set_status(req, "409 Conflict");
    else httpd_resp_set_status(req, "200 OK");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

static char *read_req_body(httpd_req_t *req, size_t max_len, size_t *out_len)
{
    if (req->content_len <= 0 || (size_t)req->content_len > max_len) return NULL;
    char *buf = malloc((size_t)req->content_len + 1);
    if (!buf) return NULL;
    size_t received = 0;
    int64_t deadline = esp_timer_get_time() + 15000000LL;
    while (received < (size_t)req->content_len) {
        if (esp_timer_get_time() > deadline) {
            free(buf);
            return NULL;
        }
        int r = httpd_req_recv(req, buf + received, (size_t)req->content_len - received);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            free(buf);
            return NULL;
        }
        received += (size_t)r;
    }
    buf[received] = '\0';
    if (out_len) *out_len = received;
    return buf;
}

static esp_err_t send_html_parts(httpd_req_t *req, const char *head, const char *css, const char *body)
{
    touch_http();
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t rc = httpd_resp_send_chunk(req, head, HTTPD_RESP_USE_STRLEN);
    if (rc == ESP_OK) rc = httpd_resp_send_chunk(req, css, HTTPD_RESP_USE_STRLEN);
    if (rc == ESP_OK) rc = httpd_resp_send_chunk(req, body, HTTPD_RESP_USE_STRLEN);
    if (rc == ESP_OK) rc = httpd_resp_send_chunk(req, NULL, 0);
    return rc;
}

static esp_err_t handle_index(httpd_req_t *req)
{
    return send_html_parts(req, SCAN_HTML_HEAD, COMMON_CSS, SCAN_HTML_BODY);
}

static esp_err_t handle_config_page(httpd_req_t *req)
{
    return send_html_parts(req, CONFIG_HTML_HEAD, COMMON_CSS, CONFIG_HTML_BODY);
}

static esp_err_t handle_get_status(httpd_req_t *req)
{
    scanner_app_status_t st;
    scanner_app_get_status(&st);
    wifi_mgr_status_t wst;
    wifi_mgr_get_status(&wst);

    const gl843_mode_profile_t *prof = gl843_get_mode_profile(st.last_mode);
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_app_desc_t *app_desc = esp_app_get_description();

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
    {
        app_config_t *cfg = calloc(1, sizeof(app_config_t));
        if (cfg) {
            app_config_get(cfg);
            cJSON_AddStringToObject(root, "hostname", cfg->hostname[0] ? cfg->hostname : "d600-scanner");
            free(cfg);
        } else {
            cJSON_AddStringToObject(root, "hostname", "d600-scanner");
        }
    }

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
    char *body = read_req_body(req, 4096, &len);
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

    if (err != ESP_OK) return send_json_str(req, "{\"error\":\"invalid config json\"}", 400);
    if (wifi_changed) wifi_mgr_reconnect();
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

static void parse_scan_params(httpd_req_t *req, scan_side_t *side, uint16_t *dpi,
                              scan_color_t *color, uint32_t *max_blocks,
                              bool *do_eject, bool *passthrough, bool *do_upload,
                              bool *has_raw_mode, gl843_scan_mode_t *raw_mode,
                              uint16_t *exp_pct)
{
    if (req->content_len <= 0) return;
    touch_http();
    size_t len = 0;
    char *body = read_req_body(req, 1024, &len);
    if (!body) return;
    cJSON *root = cJSON_ParseWithLength(body, len);
    free(body);
    if (!root) return;

    cJSON *m = cJSON_GetObjectItemCaseSensitive(root, "mode");
    if (has_raw_mode && raw_mode && cJSON_IsNumber(m) && m->valueint >= 0 && m->valueint < GL843_MODE_COUNT) {
        *has_raw_mode = true;
        *raw_mode = (gl843_scan_mode_t)m->valueint;
    }
    cJSON *sd = cJSON_GetObjectItemCaseSensitive(root, "side");
    if (cJSON_IsString(sd) && sd->valuestring) {
        if (strcmp(sd->valuestring, "back") == 0) *side = SCAN_SIDE_BACK;
        else if (strcmp(sd->valuestring, "duplex") == 0) *side = SCAN_SIDE_DUPLEX;
        else if (strcmp(sd->valuestring, "front") == 0) *side = SCAN_SIDE_FRONT;
    }
    cJSON *dp = cJSON_GetObjectItemCaseSensitive(root, "dpi");
    if (cJSON_IsNumber(dp)) *dpi = (dp->valueint >= 600) ? 600 : 300;
    cJSON *cl = cJSON_GetObjectItemCaseSensitive(root, "color");
    if (cJSON_IsString(cl) && cl->valuestring) {
        if (strcmp(cl->valuestring, "gray") == 0) *color = SCAN_COLOR_GRAY;
        else if (strcmp(cl->valuestring, "bw") == 0) *color = SCAN_COLOR_BW;
        else if (strcmp(cl->valuestring, "color") == 0) *color = SCAN_COLOR_RGB;
    }
    cJSON *mb = cJSON_GetObjectItemCaseSensitive(root, "max_blocks");
    if (cJSON_IsNumber(mb) && mb->valueint > 0 && mb->valueint <= 6400) *max_blocks = (uint32_t)mb->valueint;
    cJSON *ej = cJSON_GetObjectItemCaseSensitive(root, "eject");
    if (do_eject && cJSON_IsBool(ej)) *do_eject = cJSON_IsTrue(ej);
    cJSON *pt = cJSON_GetObjectItemCaseSensitive(root, "passthrough");
    if (passthrough && cJSON_IsBool(pt)) *passthrough = cJSON_IsTrue(pt);
    cJSON *up = cJSON_GetObjectItemCaseSensitive(root, "upload");
    if (do_upload && cJSON_IsBool(up)) *do_upload = cJSON_IsTrue(up);
    cJSON *ep = cJSON_GetObjectItemCaseSensitive(root, "exp_pct");
    if (exp_pct && cJSON_IsNumber(ep) && ep->valueint >= 50 && ep->valueint <= 200) *exp_pct = (uint16_t)ep->valueint;
    cJSON_Delete(root);
}

static esp_err_t handle_cmd_scan(httpd_req_t *req)
{
    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    scan_side_t side = cfg ? (app_config_get(cfg), cfg->default_side) : SCAN_SIDE_FRONT;
    uint16_t dpi = cfg ? cfg->default_dpi : 300;
    scan_color_t color = cfg ? cfg->default_color : SCAN_COLOR_RGB;
    bool do_upload = cfg ? cfg->auto_upload : true;
    bool do_eject = cfg ? cfg->auto_eject : true;
    free(cfg);
    bool passthrough = true;
    uint32_t max_blocks = 3200;
    uint16_t exp_pct = 0;
    bool has_raw_mode = false;
    gl843_scan_mode_t raw_mode = GL843_MODE_SIMPLEX_300_COLOR;

    parse_scan_params(req, &side, &dpi, &color, &max_blocks, &do_eject, &passthrough, &do_upload,
                      &has_raw_mode, &raw_mode, &exp_pct);

    esp_err_t rc = has_raw_mode
        ? scanner_app_cmd_scan_exp(raw_mode, max_blocks, do_eject, passthrough, do_upload, exp_pct)
        : scanner_app_cmd_scan_profile_exp(side, dpi, color, max_blocks, do_eject, passthrough, do_upload, exp_pct);
    if (rc != ESP_OK) {
        return send_json_str(req, "{\"error\":\"scanner busy or disconnected\"}", 409);
    }
    return send_json_str(req, "{\"ok\":true,\"queued\":\"scan\"}", 200);
}

static esp_err_t handle_scan_stream(httpd_req_t *req)
{
    touch_http();
    app_config_t *cfg = calloc(1, sizeof(app_config_t));
    scan_side_t side = cfg ? (app_config_get(cfg), cfg->default_side) : SCAN_SIDE_FRONT;
    uint16_t dpi = cfg ? cfg->default_dpi : 300;
    scan_color_t color = cfg ? cfg->default_color : SCAN_COLOR_RGB;
    bool do_eject = cfg ? cfg->auto_eject : true;
    free(cfg);
    bool passthrough = true;
    uint32_t max_blocks = 3200;
    uint16_t exp_pct = 0;

    parse_scan_params(req, &side, &dpi, &color, &max_blocks, &do_eject, &passthrough, NULL, NULL, NULL, &exp_pct);

    gl843_scan_mode_t hw_mode = GL843_MODE_SIMPLEX_300_COLOR;
    esp_err_t rc = scanner_app_cmd_scan_stream_exp(side, dpi, color, max_blocks, do_eject, passthrough, exp_pct, &hw_mode);
    if (rc != ESP_OK) {
        return send_json_str(req, "{\"error\":\"scanner busy or disconnected\"}", 409);
    }

    const gl843_mode_profile_t *prof = gl843_get_mode_profile(hw_mode);
    char hdr_mode[12];
    char hdr_blk[16];
    char hdr_dpi[12];
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "Access-Control-Expose-Headers", "X-D600-Mode-Id,X-D600-Mode-Name,X-D600-Dpi,X-D600-Block-Size");
    snprintf(hdr_mode, sizeof(hdr_mode), "%d", (int)hw_mode);
    httpd_resp_set_hdr(req, "X-D600-Mode-Id", hdr_mode);
    if (prof) {
        httpd_resp_set_hdr(req, "X-D600-Mode-Name", prof->name);
        snprintf(hdr_blk, sizeof(hdr_blk), "%u", (unsigned)(prof->pix_len + prof->st_len));
        httpd_resp_set_hdr(req, "X-D600-Block-Size", hdr_blk);
        snprintf(hdr_dpi, sizeof(hdr_dpi), "%u", prof->is_600dpi ? 600U : 300U);
        httpd_resp_set_hdr(req, "X-D600-Dpi", hdr_dpi);
    }

    uint8_t *chunk = malloc(16384);
    if (!chunk) {
        scanner_app_cmd_stop();
        ring_stream_abort();
        return send_json_str(req, "{\"error\":\"oom\"}", 500);
    }

    while (true) {
        size_t got = 0;
        esp_err_t rr = ring_stream_read(chunk, 16384, &got, 15000);
        if (rr != ESP_OK) {
            ESP_LOGW(TAG, "scan_stream read error: %s", esp_err_to_name(rr));
            free(chunk);
            return ESP_FAIL;
        }
        if (got == 0) break; /* Clean EOF */
        if (httpd_resp_send_chunk(req, (const char *)chunk, (ssize_t)got) != ESP_OK) {
            ESP_LOGW(TAG, "scan_stream client disconnected -> stopping scan");
            scanner_app_cmd_stop();
            ring_stream_abort();
            free(chunk);
            return ESP_FAIL;
        }
    }
    free(chunk);
    return httpd_resp_send_chunk(req, NULL, 0);
}

static esp_err_t handle_cmd_bite(httpd_req_t *req)
{
    esp_err_t rc = scanner_app_cmd_bite();
    if (rc != ESP_OK) return send_json_str(req, "{\"error\":\"busy\"}", 409);
    return send_json_str(req, "{\"ok\":true}", 200);
}

static esp_err_t handle_cmd_eject(httpd_req_t *req)
{
    bool passthrough = true;
    uint32_t steps = 0;
    if (req->content_len > 0) {
        touch_http();
        size_t len = 0;
        char *body = read_req_body(req, 512, &len);
        if (body) {
            cJSON *root = cJSON_ParseWithLength(body, len);
            free(body);
            if (root) {
                cJSON *s = cJSON_GetObjectItemCaseSensitive(root, "steps");
                if (cJSON_IsNumber(s) && s->valueint >= 0 && s->valueint <= 100000) steps = (uint32_t)s->valueint;
                cJSON *pt = cJSON_GetObjectItemCaseSensitive(root, "passthrough");
                if (cJSON_IsBool(pt)) passthrough = cJSON_IsTrue(pt);
                cJSON_Delete(root);
            }
        }
    }
    esp_err_t rc = scanner_app_cmd_eject(steps, passthrough);
    if (rc != ESP_OK) return send_json_str(req, "{\"error\":\"busy\"}", 409);
    return send_json_str(req, "{\"ok\":true}", 200);
}

static esp_err_t handle_cmd_stop(httpd_req_t *req)
{
    scanner_app_cmd_stop();
    return send_json_str(req, "{\"ok\":true}", 200);
}

static void reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(600));
    esp_restart();
}

static esp_err_t handle_ota_post(httpd_req_t *req)
{
    if (req->content_len <= 0) return send_json_str(req, "{\"error\":\"empty firmware\"}", 400);
    const esp_partition_t *update_part = esp_ota_get_next_update_partition(NULL);
    if (!update_part) return send_json_str(req, "{\"error\":\"no OTA partition\"}", 500);

    ESP_LOGI(TAG, "OTA starting -> '%s' (%d B)", update_part->label, req->content_len);
    esp_ota_handle_t ota_hdl = 0;
    if (esp_ota_begin(update_part, OTA_WITH_SEQUENTIAL_WRITES, &ota_hdl) != ESP_OK) {
        return send_json_str(req, "{\"error\":\"esp_ota_begin failed\"}", 500);
    }
    char *buf = malloc(4096);
    if (!buf) {
        esp_ota_abort(ota_hdl);
        return send_json_str(req, "{\"error\":\"oom\"}", 500);
    }
    size_t remaining = (size_t)req->content_len;
    int64_t deadline = esp_timer_get_time() + 120000000LL;
    while (remaining > 0) {
        if (esp_timer_get_time() > deadline) {
            free(buf);
            esp_ota_abort(ota_hdl);
            return send_json_str(req, "{\"error\":\"ota timeout\"}", 500);
        }
        size_t want = (remaining > 4096) ? 4096 : remaining;
        int r = httpd_req_recv(req, buf, want);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            free(buf);
            esp_ota_abort(ota_hdl);
            return send_json_str(req, "{\"error\":\"ota recv failed\"}", 500);
        }
        if (esp_ota_write(ota_hdl, buf, (size_t)r) != ESP_OK) {
            free(buf);
            esp_ota_abort(ota_hdl);
            return send_json_str(req, "{\"error\":\"esp_ota_write failed\"}", 500);
        }
        remaining -= (size_t)r;
    }
    free(buf);
    if (esp_ota_end(ota_hdl) != ESP_OK || esp_ota_set_boot_partition(update_part) != ESP_OK) {
        return send_json_str(req, "{\"error\":\"ota finalize failed\"}", 500);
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
    cfg.max_uri_handlers = 18;
    cfg.recv_wait_timeout = 15;
    cfg.send_wait_timeout = 15;

    httpd_handle_t srv = NULL;
    esp_err_t err = httpd_start(&srv, &cfg);
    if (err != ESP_OK) return err;

    const httpd_uri_t uris[] = {
        { .uri = "/api/ota",             .method = HTTP_POST, .handler = handle_ota_post },
        { .uri = "/",                    .method = HTTP_GET,  .handler = handle_index },
        { .uri = "/config",              .method = HTTP_GET,  .handler = handle_config_page },
        { .uri = "/api/status",          .method = HTTP_GET,  .handler = handle_get_status },
        { .uri = "/api/config",          .method = HTTP_GET,  .handler = handle_get_config },
        { .uri = "/api/config",          .method = HTTP_POST, .handler = handle_post_config },
        { .uri = "/api/config/reset",    .method = HTTP_POST, .handler = handle_reset_config },
        { .uri = "/api/test_connection", .method = HTTP_POST, .handler = handle_test_connection },
        { .uri = "/api/scan",            .method = HTTP_POST, .handler = handle_cmd_scan },
        { .uri = "/api/scan_stream",     .method = HTTP_POST, .handler = handle_scan_stream },
        { .uri = "/api/bite",            .method = HTTP_POST, .handler = handle_cmd_bite },
        { .uri = "/api/eject",           .method = HTTP_POST, .handler = handle_cmd_eject },
        { .uri = "/api/stop",            .method = HTTP_POST, .handler = handle_cmd_stop },
    };
    _Static_assert(sizeof(uris) / sizeof(uris[0]) <= 18, "Increase cfg.max_uri_handlers to match uris[]");
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        esp_err_t reg_err = httpd_register_uri_handler(srv, &uris[i]);
        if (reg_err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to register URI %s (%s)", uris[i].uri, esp_err_to_name(reg_err));
        }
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
        ESP_LOGI(TAG, "Web server stopped");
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
