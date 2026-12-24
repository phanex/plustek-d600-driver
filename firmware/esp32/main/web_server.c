/*
 * web_server.c — Scan-to-Browser Web UI (client-side decoder, crop, rotate, JPG/PNG, API send),
 * /config settings page, direct /api/scan_stream endpoint, REST API, and OTA updater.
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
":root{--bg:#0b1120;--card:#111827;--bd:#1f2937;--tx:#f1f5f9;--mut:#94a3b8;--pri:#0284c7;--prih:#0369a1;--ok:#10b981;--warn:#d97706;--err:#ef4444;}"
"*{box-sizing:border-box}body{font-family:system-ui,-apple-system,sans-serif;background:var(--bg);color:var(--tx);margin:0;padding:16px;}"
".app{max-width:860px;margin:0 auto;display:grid;gap:14px;}"
".hdr{display:flex;justify-content:space-between;align-items:center;gap:10px;background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:12px 16px;flex-wrap:wrap;}"
".hdr h1{margin:0;font-size:1.12rem;font-weight:700;}"
".hdr-r{display:flex;gap:8px;align-items:center;flex-wrap:wrap;}"
".pill{padding:5px 10px;border-radius:999px;font-size:.78rem;font-weight:600;background:#1e293b;color:#cbd5e1;white-space:nowrap;}"
".pill.ready{background:rgba(16,185,129,.16);color:#34d399;}.pill.busy{background:rgba(2,132,199,.22);color:#38bdf8;}.pill.err{background:rgba(239,68,68,.18);color:#f87171;}"
".card{background:var(--card);border:1px solid var(--bd);border-radius:12px;padding:16px;display:grid;gap:12px;}"
".lbl{font-size:.8rem;color:var(--mut);font-weight:600;margin-bottom:5px;display:block;}"
".seg{display:grid;grid-auto-flow:column;grid-auto-columns:1fr;gap:5px;background:var(--bg);padding:4px;border-radius:9px;border:1px solid var(--bd);}"
".seg button{background:transparent;color:var(--mut);border:0;border-radius:6px;padding:8px 6px;font-weight:600;font-size:.85rem;cursor:pointer;}"
".seg button.act{background:#1e293b;color:#fff;box-shadow:inset 0 0 0 1px #38bdf8;}"
".row2{display:grid;grid-template-columns:1fr 1fr;gap:10px;}"
".row3{display:grid;grid-template-columns:repeat(3,1fr);gap:10px;}"
"@media(max-width:600px){.row2,.row3{grid-template-columns:1fr;}}"
".actions{display:flex;gap:8px;flex-wrap:wrap;align-items:center;}"
".btn{border:0;border-radius:9px;padding:10px 15px;font-weight:600;font-size:.9rem;cursor:pointer;color:#fff;background:var(--pri);text-decoration:none;display:inline-flex;align-items:center;justify-content:center;gap:6px;}"
".btn:hover{background:var(--prih);}.btn.sec{background:#334155;}.btn.sec:hover{background:#475569;}"
".btn.ok{background:#059669;}.btn.err{background:var(--err);}.btn.sm{padding:6px 10px;font-size:.8rem;}"
".btn:disabled{opacity:.45;cursor:not-allowed;}"
".grow{flex:1;}"
"input,select{width:100%;background:var(--bg);color:var(--tx);border:1px solid #334155;border-radius:8px;padding:8px 10px;font-size:.88rem;}"
".chk{display:flex;align-items:center;gap:7px;font-size:.85rem;color:#cbd5e1;cursor:pointer;user-select:none;}.chk input{width:auto;}"
".sub{font-size:.8rem;color:var(--mut);}"
".note{font-size:.83rem;min-height:1.1em;color:#34d399;}.note.bad{color:#f87171;}"
".pgrid{display:grid;grid-template-columns:repeat(auto-fit,minmax(300px,1fr));gap:14px;}"
".cwrap{background:#020617;border:1px solid var(--bd);border-radius:8px;padding:6px;display:flex;justify-content:center;align-items:flex-start;overflow:auto;max-height:70vh;}"
".cwrap canvas{max-width:100%;height:auto;border-radius:4px;background:#000;}"
".sliders{display:grid;grid-template-columns:1fr 1fr;gap:8px 12px;font-size:.78rem;color:var(--mut);}"
".sliders input[type=range]{padding:0;height:6px;border:0;}"
"details{border-top:1px solid var(--bd);padding-top:10px;}summary{cursor:pointer;font-size:.84rem;color:var(--mut);font-weight:600;}"
".diag{font-size:.78rem;color:var(--mut);font-family:monospace;line-height:1.5;}";

static const char SCAN_HTML_HEAD[] =
"<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>Plustek D600 — Scan</title><style>";

static const char SCAN_HTML_BODY[] =
"</style></head><body><div class='app'>"
"<div class='hdr'><div><h1>Plustek D600</h1><div class='sub' id='sub'>Connecting…</div></div>"
"<div class='hdr-r'><span class='pill' id='pill'>…</span>"
"<a class='btn sec sm' href='/config'>&#9881; Config</a></div></div>"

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
"<label class='chk'><input type='checkbox' id='opt_enh' checked onchange='renderAll()'> Doc enhance</label>"
"<span class='sub' style='margin-left:auto'>Eject: Passthrough</span>"
"</div>"

"<div class='actions'>"
"<button class='btn grow' id='bstream' onclick='scanToBrowser()'>Scan to Browser</button>"
"<button class='btn sec' id='bserv' onclick='scanToServer()'>Scan to Server</button>"
"<button class='btn sec' id='beject' onclick='doEject()'>Eject</button>"
"<button class='btn err' id='bstop' style='display:none' onclick='doStop()'>Stop</button>"
"</div>"
"<div class='note' id='msg'></div>"
"</div>"

"<div id='results' class='pgrid' style='display:none'></div>"

"<div class='card' id='api_card' style='display:none'>"
"<div class='lbl' style='margin:0'>Send processed image(s) to API</div>"
"<div class='row2'>"
"<div><label class='lbl'>Target API URL</label><input id='api_url' placeholder='http://192.168.0.177:8080/ingest'></div>"
"<div><label class='lbl'>Auth Header (optional, e.g. Authorization: Bearer ...)</label><input id='api_auth' placeholder='Bearer token'></div>"
"</div>"
"<div class='actions'>"
"<select id='api_fmt' style='width:auto'><option value='image/jpeg'>JPEG (92%)</option><option value='image/png'>PNG</option></select>"
"<button class='btn ok' id='bsend' onclick='sendToApi()'>Send to API</button>"
"<span class='note' id='msg_api'></span>"
"</div></div>"

"</div><script>"
"const sel={side:'front',dpi:300,color:'color'};"
"const MODES={0:{w:1240,blk:29760,d:0,g:0,dpi:300},1:{w:1240,blk:59520,d:1,g:0,dpi:300},2:{w:2480,blk:59520,d:0,g:0,dpi:600},"
"3:{w:1240,blk:9920,d:0,g:1,dpi:300},4:{w:1240,blk:19840,d:1,g:1,dpi:300},5:{w:2480,blk:119040,d:1,g:0,dpi:600},6:{w:2480,blk:39680,d:1,g:1,dpi:600}};"
"let pages=[];let scanAbort=null;"
"function setMsg(id,t,bad){const e=document.getElementById(id);e.textContent=t||'';e.className='note'+(bad?' bad':'');}"
"function pick(k,v){sel[k]=v;renderSeg();}"
"function renderSeg(){['side','dpi','color'].forEach(k=>{document.querySelectorAll('#s_'+k+' button').forEach(b=>b.classList.toggle('act',String(b.dataset.v)===String(sel[k])));});}"
"renderSeg();"
"try{document.getElementById('api_url').value=localStorage.getItem('d600_api_url')||'';document.getElementById('api_auth').value=localStorage.getItem('d600_api_auth')||'';}catch(e){}"

"function mirrorRow(rgba,w,h){const out=new Uint8ClampedArray(rgba.length);for(let y=0;y<h;y++){const ro=y*w*4;for(let x=0;x<w;x++){const s=ro+(w-1-x)*4,d=ro+x*4;out[d]=rgba[s];out[d+1]=rgba[s+1];out[d+2]=rgba[s+2];out[d+3]=rgba[s+3];}}return out;}"
"function decodeRaw(buf,modeId,wantSide,wantColor){"
"const m=MODES[modeId];if(!m)throw new Error('Unknown mode '+modeId);"
"const nBlk=Math.floor(buf.length/m.blk);if(nBlk<1)throw new Error('Empty scan ('+buf.length+' B)');"
"const h=nBlk*8,w=m.w,out=[];"
"const makePage=(name,rgba,pw,ph,mir)=>{const rx=mir?mirrorRow(rgba,pw,ph):rgba;return{name,rgba:rx,w:pw,h:ph,dpi:m.dpi,wantColor,isGray:!!m.g,rot:0,crop:{t:0,b:0,l:0,r:0},autoBox:null,skew:null,enhCv:null,rawCv:null,cv:null};};"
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
"if(wantColor==='gray'){out.forEach(p=>{if(p.isGray)return;const a=p.rgba;for(let i=0;i<a.length;i+=4){const v=Math.round(0.299*a[i]+0.587*a[i+1]+0.114*a[i+2]);a[i]=a[i+1]=a[i+2]=v;}});}"
"return out;}"

"function findAutoCrop(rgba,w,h){"
"let top=0,bot=h-1,left=0,right=w-1;"
"const lum=i=>0.299*rgba[i]+0.587*rgba[i+1]+0.114*rgba[i+2];"
"const xs=[];for(let x=0;x<w;x+=4)xs.push(x);"
"const rNeed=Math.max(1,Math.floor(xs.length*0.15));"
"const rHit=y=>{let g=0,o=y*w*4;for(let k=0;k<xs.length;k++){if(lum(o+xs[k]*4)>36&&++g>rNeed)return true;}return false;};"
"while(top<h-1&&!rHit(top))top++;"
"while(bot>top&&!rHit(bot))bot--;"
"const ys=[];for(let y=top;y<=bot;y+=4)ys.push(y);"
"const cNeed=Math.max(1,Math.floor(ys.length*0.15));"
"const cHit=x=>{let g=0;for(let k=0;k<ys.length;k++){if(lum((ys[k]*w+x)*4)>36&&++g>cNeed)return true;}return false;};"
"while(left<w-1&&!cHit(left))left++;"
"while(right>left&&!cHit(right))right--;"
"top=Math.max(0,top-4);bot=Math.min(h-1,bot+4);left=Math.max(0,left-4);right=Math.min(w-1,right+4);"
"if(bot-top<32||right-left<32)return{x:0,y:0,w,h};"
"return{x:left,y:top,w:right-left+1,h:bot-top+1};}"

"function estimateSkew(rgba,w,h,bx){"
"const sc=Math.min(1,260/bx.w,420/bx.h);const tw=Math.max(32,Math.round(bx.w*sc)),th=Math.max(32,Math.round(bx.h*sc));"
"const g=new Uint8Array(tw*th);let mn=255,mx=0;"
"for(let y=0;y<th;y++){const sy=Math.min(h-1,Math.floor(bx.y+(y+0.5)/sc));for(let x=0;x<tw;x++){const sx=Math.min(w-1,Math.floor(bx.x+(x+0.5)/sc));const i=(sy*w+sx)*4;const v=Math.round(0.299*rgba[i]+0.587*rgba[i+1]+0.114*rgba[i+2]);g[y*tw+x]=v;if(v<mn)mn=v;if(v>mx)mx=v;}}"
"if(mx-mn<30)return 0;"
"const edge=new Uint8Array(tw*th);const thr=Math.max(24,Math.round((mx-mn)*0.22));let nEdge=0;"
"for(let y=1;y<th-1;y++){const ro=y*tw;for(let x=1;x<tw-1;x++){const d=Math.abs(g[ro+x+1]-g[ro+x-1])+Math.abs(g[ro+tw+x]-g[ro-tw+x]);if(d>thr&&g[ro+x]>28){edge[ro+x]=1;nEdge++;}}}"
"if(nEdge<80)return 0;"
"const score=deg=>{const t=Math.tan(deg*Math.PI/180);const rows=new Int32Array(th+40);const off=20;"
"for(let y=0;y<th;y+=2){const ro=y*tw;for(let x=0;x<tw;x+=2){if(!edge[ro+x])continue;const ry=Math.round(y+(x-tw/2)*t)+off;if(ry>=0&&ry<rows.length)rows[ry]++;}}"
"let s1=0,s2=0;for(let i=0;i<rows.length;i++){const v=rows[i];s1+=v;s2+=v*v;}return s2-s1*s1/rows.length;};"
"let best=0,bv=-1;for(let a=-8;a<=8;a+=0.5){const v=score(a);if(v>bv){bv=v;best=a;}}"
"let fb=best;for(let a=best-0.5;a<=best+0.5;a+=0.1){const v=score(a);if(v>bv){bv=v;fb=a;}}"
"return Math.abs(fb)>=0.15?fb:0;}"

"function morphClose(src,w,h,r){"
"const t1=new Float32Array(w*h),t2=new Float32Array(w*h),out=new Float32Array(w*h);"
"for(let y=0;y<h;y++){const o=y*w;for(let x=0;x<w;x++){let m=0;for(let k=-r;k<=r;k++){const xx=x+k;if(xx>=0&&xx<w&&src[o+xx]>m)m=src[o+xx];}t1[o+x]=m;}}"
"for(let y=0;y<h;y++){for(let x=0;x<w;x++){let m=0;for(let k=-r;k<=r;k++){const yy=y+k;if(yy>=0&&yy<h&&t1[yy*w+x]>m)m=t1[yy*w+x];}t2[y*w+x]=m;}}"
"for(let y=0;y<h;y++){const o=y*w;for(let x=0;x<w;x++){let m=255;for(let k=-r;k<=r;k++){const xx=x+k;if(xx>=0&&xx<w&&t2[o+xx]<m)m=t2[o+xx];}t1[o+x]=m;}}"
"for(let y=0;y<h;y++){for(let x=0;x<w;x++){let m=255;for(let k=-r;k<=r;k++){const yy=y+k;if(yy>=0&&yy<h&&t1[yy*w+x]<m)m=t1[yy*w+x];}out[y*w+x]=m;}}"
"return out;}"

"function boxBlur(src,w,h,r){"
"const t=new Float32Array(w*h),out=new Float32Array(w*h);"
"for(let y=0;y<h;y++){const o=y*w;for(let x=0;x<w;x++){let s=0,c=0;for(let k=-r;k<=r;k++){const xx=x+k;if(xx>=0&&xx<w){s+=src[o+xx];c++;}}t[o+x]=s/c;}}"
"for(let y=0;y<h;y++){for(let x=0;x<w;x++){let s=0,c=0;for(let k=-r;k<=r;k++){const yy=y+k;if(yy>=0&&yy<h){s+=t[yy*w+x];c++;}}out[y*w+x]=s/c;}}"
"return out;}"

"function buildEnhanced(p){"
"if(p.enhCv)return p.enhCv;"
"const {rgba,w,h,dpi,wantColor}=p;const n=w*h;"
"const lum=new Uint8Array(n);for(let i=0,j=0;i<n;i++,j+=4)lum[i]=Math.round(0.299*rgba[j]+0.587*rgba[j+1]+0.114*rgba[j+2]);"
"const sw=Math.max(16,Math.round(w/8)),sh=Math.max(16,Math.round(h/8));"
"const small=new Float32Array(sw*sh);"
"for(let y=0;y<sh;y++){const y0=Math.floor(y*h/sh),y1=Math.max(y0+1,Math.floor((y+1)*h/sh));"
"for(let x=0;x<sw;x++){const x0=Math.floor(x*w/sw),x1=Math.max(x0+1,Math.floor((x+1)*w/sw));"
"let s=0,c=0;for(let yy=y0;yy<y1;yy++){const ro=yy*w;for(let xx=x0;xx<x1;xx++){s+=lum[ro+xx];c++;}}small[y*sw+x]=s/c;}}"
"const cl=morphClose(small,sw,sh,4);const br=Math.min(dpi>=600?7:5,Math.max(2,Math.floor(Math.min(sw,sh)/4)));"
"const bgS=boxBlur(cl,sw,sh,br);"
"const hist=new Uint32Array(256);const norm=new Uint8Array(n);"
"for(let y=0;y<h;y++){const fy=Math.min(sh-1.001,y*(sh-1)/Math.max(1,h-1)),iy=Math.floor(fy),dy=fy-iy;"
"for(let x=0;x<w;x++){const fx=Math.min(sw-1.001,x*(sw-1)/Math.max(1,w-1)),ix=Math.floor(fx),dx=fx-ix;"
"const b00=bgS[iy*sw+ix],b10=bgS[iy*sw+ix+1],b01=bgS[(iy+1)*sw+ix],b11=bgS[(iy+1)*sw+ix+1];"
"const bg=Math.max(16,(b00*(1-dx)+b10*dx)*(1-dy)+(b01*(1-dx)+b11*dx)*dy);"
"const idx=y*w+x;const v=Math.min(255,Math.round(lum[idx]*255/bg));norm[idx]=v;hist[v]++;}}"
"const pct=q=>{const tgt=n*q;let acc=0;for(let i=0;i<256;i++){acc+=hist[i];if(acc>=tgt)return i;}return 255;};"
"const bp=Math.min(68,pct(0.015)),wp=Math.max(212,pct(0.90)),span=Math.max(32,wp-bp);"
"const lut=new Uint8Array(256);const gm=wantColor==='color'?1.08:1.12;"
"for(let i=0;i<256;i++){let t=Math.max(0,Math.min(1,(i-bp)/span));let v=Math.round(Math.pow(t,gm)*255);if(v>=238)v=255;lut[i]=v;}"
"const out=new Uint8ClampedArray(rgba.length);"
"for(let i=0,j=0;i<n;i++,j+=4){const nl=lut[norm[i]];"
"if(wantColor==='bw'){const v=nl>=165?255:0;out[j]=out[j+1]=out[j+2]=v;}"
"else if(wantColor==='gray'||p.isGray){out[j]=out[j+1]=out[j+2]=nl;}"
"else{const r=rgba[j],g=rgba[j+1],b=rgba[j+2],ol=Math.max(1,lum[i]);"
"const sat=Math.max(r,g,b)-Math.min(r,g,b);"
"if(nl>235&&sat<22){out[j]=out[j+1]=out[j+2]=255;}"
"else{const cw=Math.max(0,Math.min(1,(sat-18)/32));const tl=nl*(1-cw)+ol*cw;const k=tl/ol;"
"out[j]=Math.min(255,Math.round(r*k));out[j+1]=Math.min(255,Math.round(g*k));out[j+2]=Math.min(255,Math.round(b*k));}}"
"out[j+3]=255;}"
"const c=document.createElement('canvas');c.width=w;c.height=h;c.getContext('2d').putImageData(new ImageData(out,w,h),0,0);"
"p.enhCv=c;return c;}"

"function getRawCv(p){if(!p.rawCv){const c=document.createElement('canvas');c.width=p.w;c.height=p.h;"
"if(p.wantColor==='bw'){const a=new Uint8ClampedArray(p.rgba.length);for(let i=0;i<a.length;i+=4){const v=(0.299*p.rgba[i]+0.587*p.rgba[i+1]+0.114*p.rgba[i+2])>=140?255:0;a[i]=a[i+1]=a[i+2]=v;a[i+3]=255;}c.getContext('2d').putImageData(new ImageData(a,p.w,p.h),0,0);}"
"else{c.getContext('2d').putImageData(new ImageData(p.rgba,p.w,p.h),0,0);}p.rawCv=c;}return p.rawCv;}"

"function renderPage(idx){"
"const p=pages[idx];if(!p)return;"
"const doCrop=document.getElementById('opt_crop').checked;"
"const doDesk=document.getElementById('opt_deskew').checked;"
"const doEnh=document.getElementById('opt_enh').checked;"
"if(!p.autoBox)p.autoBox=findAutoCrop(p.rgba,p.w,p.h);"
"if(p.skew===null)p.skew=estimateSkew(p.rgba,p.w,p.h,p.autoBox);"
"const bx=doCrop?p.autoBox:{x:0,y:0,w:p.w,h:p.h};"
"const sx=Math.max(0,Math.min(p.w-1,Math.round(bx.x+bx.w*p.crop.l/100)));"
"const sy=Math.max(0,Math.min(p.h-1,Math.round(bx.y+bx.h*p.crop.t/100)));"
"const sw=Math.max(1,Math.min(p.w-sx,Math.round(bx.w*(100-p.crop.l-p.crop.r)/100)));"
"const sh=Math.max(1,Math.min(p.h-sy,Math.round(bx.h*(100-p.crop.t-p.crop.b)/100)));"
"const src=doEnh?buildEnhanced(p):getRawCv(p);"
"const cv=p.cv;const rot=((p.rot%360)+360)%360;const swap=(rot===90||rot===270);"
"const desk=doDesk?p.skew:0;"
"cv.width=swap?sh:sw;cv.height=swap?sw:sh;"
"const ctx=cv.getContext('2d');ctx.save();"
"ctx.fillStyle=doEnh?'#fff':'#000';ctx.fillRect(0,0,cv.width,cv.height);"
"ctx.translate(cv.width/2,cv.height/2);ctx.rotate((rot+desk)*Math.PI/180);"
"ctx.drawImage(src,sx,sy,sw,sh,-sw/2,-sh/2,sw,sh);ctx.restore();"
"const info=document.getElementById('pi_'+idx);if(info)info.textContent=cv.width+'×'+cv.height+' px · rot '+rot+'°'+(desk?(' · skew '+(-desk).toFixed(1)+'°'):'');}"

"function renderAll(){pages.forEach((_,i)=>renderPage(i));}"
"function rotPage(i,d){pages[i].rot+=d;renderPage(i);}"
"function setCrop(i,k,v){pages[i].crop[k]=Number(v);renderPage(i);}"
"function resetCrop(i){pages[i].crop={t:0,b:0,l:0,r:0};['t','b','l','r'].forEach(k=>{const el=document.getElementById('cr_'+i+'_'+k);if(el)el.value=0;});renderPage(i);}"
"function savePage(i,mime,ext){pages[i].cv.toBlob(b=>{const a=document.createElement('a');a.href=URL.createObjectURL(b);"
"a.download='d600_'+pages[i].name+'_'+Date.now()+'.'+ext;a.click();setTimeout(()=>URL.revokeObjectURL(a.href),3000);},mime,0.92);}"

"function buildResultUI(){"
"const box=document.getElementById('results');box.innerHTML='';"
"if(!pages.length){box.style.display='none';document.getElementById('api_card').style.display='none';return;}"
"box.style.display='grid';document.getElementById('api_card').style.display='grid';"
"pages.forEach((p,i)=>{"
"const c=document.createElement('div');c.className='card';"
"c.innerHTML=`<div class='actions' style='justify-content:space-between'><strong>${p.name.toUpperCase()}</strong><span class='sub' id='pi_${i}'></span></div>`"
"+`<div class='cwrap'><canvas id='cv_${i}'></canvas></div>`"
"+`<div class='actions'>`"
"+`<button class='btn sec sm' onclick='rotPage(${i},-90)'>&#8634; 90°</button>`"
"+`<button class='btn sec sm' onclick='rotPage(${i},90)'>&#8635; 90°</button>`"
"+`<button class='btn sec sm' onclick='rotPage(${i},180)'>180°</button>`"
"+`<button class='btn sec sm' onclick='resetCrop(${i})'>Reset Crop</button>`"
"+`<button class='btn ok sm' style='margin-left:auto' onclick='savePage(${i},\"image/png\",\"png\")'>Save PNG</button>`"
"+`<button class='btn sm' onclick='savePage(${i},\"image/jpeg\",\"jpg\")'>Save JPG</button></div>`"
"+`<details><summary>Manual crop (%)</summary><div class='sliders' style='margin-top:8px'>`"
"+`<label>Top <input id='cr_${i}_t' type='range' min='0' max='40' value='0' oninput='setCrop(${i},\"t\",this.value)'></label>`"
"+`<label>Bottom <input id='cr_${i}_b' type='range' min='0' max='40' value='0' oninput='setCrop(${i},\"b\",this.value)'></label>`"
"+`<label>Left <input id='cr_${i}_l' type='range' min='0' max='40' value='0' oninput='setCrop(${i},\"l\",this.value)'></label>`"
"+`<label>Right <input id='cr_${i}_r' type='range' min='0' max='40' value='0' oninput='setCrop(${i},\"r\",this.value)'></label></div></details>`;"
"box.appendChild(c);p.cv=document.getElementById('cv_'+i);renderPage(i);});}"

"async function scanToBrowser(){"
"setMsg('msg','Starting stream…');document.getElementById('bstream').disabled=true;document.getElementById('bstop').style.display='inline-flex';"
"scanAbort=new AbortController();"
"try{"
"const res=await fetch('/api/scan_stream',{method:'POST',headers:{'Content-Type':'application/json'},signal:scanAbort.signal,"
"body:JSON.stringify({side:sel.side,dpi:sel.dpi,color:sel.color,eject:true,passthrough:true})});"
"if(!res.ok){const txt=await res.text();throw new Error(txt||('HTTP '+res.status));}"
"const modeId=Number(res.headers.get('X-D600-Mode-Id')||0);"
"const reader=res.body.getReader();const chunks=[];let total=0;"
"while(true){const{done,value}=await reader.read();if(done)break;chunks.push(value);total+=value.length;"
"setMsg('msg','Streaming… '+Math.round(total/1024)+' KB');}"
"const raw=new Uint8Array(total);let off=0;for(const ch of chunks){raw.set(ch,off);off+=ch.length;}"
"setMsg('msg','Decoding '+Math.round(total/1024)+' KB…');"
"await new Promise(r=>setTimeout(r,20));"
"pages=decodeRaw(raw,modeId,sel.side,sel.color);buildResultUI();"
"setMsg('msg','Done: '+Math.round(total/1024)+' KB · '+pages.length+' page(s) in browser RAM');"
"}catch(e){setMsg('msg','Scan error: '+(e.message||e),true);}"
"finally{document.getElementById('bstream').disabled=false;document.getElementById('bstop').style.display='none';scanAbort=null;refresh();}}"

"async function scanToServer(){"
"setMsg('msg','Starting server upload scan…');"
"const r=await fetch('/api/scan',{method:'POST',headers:{'Content-Type':'application/json'},"
"body:JSON.stringify({side:sel.side,dpi:sel.dpi,color:sel.color,eject:true,passthrough:true,upload:true})});"
"const d=await r.json();setMsg('msg',r.ok?'Scanning to server…':(d.error||'Busy'),!r.ok);refresh();}"

"async function doEject(){await fetch('/api/eject',{method:'POST',headers:{'Content-Type':'application/json'},body:'{\"passthrough\":true}'});setMsg('msg','Ejecting…');}"
"async function doStop(){if(scanAbort)scanAbort.abort();await fetch('/api/stop',{method:'POST'});setMsg('msg','Stopping…');}"

"async function sendToApi(){"
"const url=document.getElementById('api_url').value.trim();if(!url){setMsg('msg_api','Enter API URL',true);return;}"
"const auth=document.getElementById('api_auth').value.trim();"
"try{localStorage.setItem('d600_api_url',url);localStorage.setItem('d600_api_auth',auth);}catch(e){}"
"const fmt=document.getElementById('api_fmt').value,ext=(fmt==='image/png'?'png':'jpg');"
"const fd=new FormData();"
"for(let i=0;i<pages.length;i++){const blob=await new Promise(r=>pages[i].cv.toBlob(r,fmt,0.92));fd.append('file',blob,'d600_'+pages[i].name+'.'+ext);}"
"const hdrs={};if(auth){const sp=auth.indexOf(':');if(sp>0)hdrs[auth.slice(0,sp).trim()]=auth.slice(sp+1).trim();else hdrs['Authorization']=auth;}"
"setMsg('msg_api','Uploading…');try{const r=await fetch(url,{method:'POST',headers:hdrs,body:fd});"
"setMsg('msg_api',r.ok?('Sent (HTTP '+r.status+')'):('HTTP '+r.status),!r.ok);}catch(e){setMsg('msg_api','CORS/Network error: '+e.message,true);}}"

"async function refresh(){try{const s=await(await fetch('/api/status')).json();"
"const p=document.getElementById('pill'),busy=['SCANNING','UPLOADING','BITING','EJECTING'].includes(s.state);"
"const lbl={DISCONNECTED:'No USB',IDLE_EMPTY:'Insert paper',BITING:'Loading…',PAPER_CLAMPED:'Ready',SCANNING:'Scanning…',UPLOADING:'Uploading…',EJECTING:'Ejecting…',ERROR:'Error'}[s.state]||s.state;"
"p.textContent=lbl;p.className='pill '+(s.state==='PAPER_CLAMPED'?'ready':(busy?'busy':(s.state==='ERROR'?'err':'')));"
"document.getElementById('sub').textContent=(s.sta_connected?s.sta_ip:('AP '+s.ap_ip))+' · '+(s.app_version||'');"
"}catch(e){}}"
"setInterval(refresh,2000);refresh();"
"</script></body></html>";

static const char CONFIG_HTML_HEAD[] =
"<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>Plustek D600 — Config</title><style>";

static const char CONFIG_HTML_BODY[] =
"</style></head><body><div class='app'>"
"<div class='hdr'><div><h1>D600 Settings</h1><div class='sub' id='csub'>Hold BOOT at reset for offline AP config</div></div>"
"<div class='hdr-r'><a class='btn sec sm' href='/'>&larr; Back to Scan</a></div></div>"

"<div class='card'>"
"<div class='row2'><div><label class='lbl'>Wi-Fi Network (SSID)</label><input id='wifi_ssid'></div>"
"<div><label class='lbl'>Wi-Fi Password <span id='wps'></span></label><input type='password' id='wifi_pass' placeholder='Leave blank to keep'></div></div>"
"<div class='row2'><div><label class='lbl'>Hostname</label><input id='hostname'></div>"
"<div><label class='lbl'>Server Upload URL (for button scan)</label><input id='upload_url' placeholder='https://host/upload'></div></div>"
"<div class='row2'><div><label class='lbl'>Auth Header Name</label><input id='auth_header' placeholder='Authorization'></div>"
"<div><label class='lbl'>Auth Token <span id='ats'></span></label><input type='password' id='auth_token' placeholder='Leave blank to keep'></div></div>"
"<div class='actions'>"
"<label class='chk'><input type='checkbox' id='auto_upload'> Auto-upload on button</label>"
"<label class='chk'><input type='checkbox' id='auto_eject'> Auto-eject</label>"
"<label class='chk'><input type='checkbox' id='tls_skip_verify'> Skip TLS verify</label>"
"<label class='chk'><input type='checkbox' id='outbound_only'> Disable Web UI unless BOOT</label>"
"</div>"
"<div class='row3'>"
"<div><label class='lbl'>Button window (ms)</label><input type='number' id='btn_window_ms' min='150' max='1500'></div>"
"<div><label class='lbl'>Idle remind (min, 0=off)</label><input type='number' id='idle_remind_min' min='0' max='1440'></div>"
"<div><label class='lbl'>Admin timeout (min)</label><input type='number' id='admin_timeout_min' min='1' max='120'></div>"
"</div>"
"<details><summary>Button Actions</summary><div style='display:grid;gap:8px;margin-top:8px'>"
"<div class='row3'><div><label class='lbl'>Single</label><select id='b1_act'><option value='scan'>Scan</option><option value='eject'>Eject</option><option value='none'>Off</option></select></div>"
"<div><label class='lbl'>Side/DPI</label><select id='b1_sd'><option value='front|300'>Front 300</option><option value='front|600'>Front 600</option><option value='duplex|300'>Duplex 300</option><option value='duplex|600'>Duplex 600</option></select></div>"
"<div><label class='lbl'>Color</label><select id='b1_c'><option value='color'>Color</option><option value='gray'>Gray</option><option value='bw'>B&amp;W</option></select></div></div>"
"<div class='row3'><div><label class='lbl'>Double</label><select id='b2_act'><option value='scan'>Scan</option><option value='eject'>Eject</option><option value='none'>Off</option></select></div>"
"<div><label class='lbl'>Side/DPI</label><select id='b2_sd'><option value='front|300'>Front 300</option><option value='front|600'>Front 600</option><option value='duplex|300'>Duplex 300</option><option value='duplex|600'>Duplex 600</option></select></div>"
"<div><label class='lbl'>Color</label><select id='b2_c'><option value='color'>Color</option><option value='gray'>Gray</option><option value='bw'>B&amp;W</option></select></div></div>"
"<div class='row3'><div><label class='lbl'>Triple</label><select id='b3_act'><option value='eject'>Eject</option><option value='scan'>Scan</option><option value='wifi_ap'>Setup AP</option><option value='none'>Off</option></select></div>"
"<div><label class='lbl'>Side/DPI</label><select id='b3_sd'><option value='front|300'>Front 300</option><option value='front|600'>Front 600</option><option value='duplex|300'>Duplex 300</option><option value='duplex|600'>Duplex 600</option></select></div>"
"<div><label class='lbl'>Color</label><select id='b3_c'><option value='color'>Color</option><option value='gray'>Gray</option><option value='bw'>B&amp;W</option></select></div></div>"
"</div></details>"
"<div class='actions'>"
"<button class='btn grow' onclick='saveCfg()'>Save Settings</button>"
"<button class='btn sec' onclick='testConn()'>Test Server</button>"
"<button class='btn err sm' onclick='resetCfg()'>Factory Reset</button>"
"</div><div class='note' id='m_cfg'></div></div>"

"<div class='card'><div class='lbl' style='margin:0'>Firmware OTA Update (.bin)</div>"
"<div class='actions'><input type='file' id='ota_file' accept='.bin' class='grow'>"
"<button class='btn sec' onclick='doOta()'>Upload &amp; Reboot</button></div>"
"<div class='note' id='m_ota'></div>"
"<div class='diag' id='diag'></div></div>"
"</div><script>"
"function sm(id,t,b){const e=document.getElementById(id);e.textContent=t||'';e.className='note'+(b?' bad':'');}"
"function sr(p,r){if(!r)return;document.getElementById(p+'_act').value=r.action||'none';document.getElementById(p+'_sd').value=(r.side||'front')+'|'+(r.dpi||300);document.getElementById(p+'_c').value=r.color||'color';}"
"function gr(p){const[s,d]=document.getElementById(p+'_sd').value.split('|');return{action:document.getElementById(p+'_act').value,side:s,dpi:+d,color:document.getElementById(p+'_c').value,passthrough:true};}"
"async function load(){const c=await(await fetch('/api/config')).json();"
"['wifi_ssid','hostname','upload_url','auth_header'].forEach(k=>document.getElementById(k).value=c[k]||'');"
"document.getElementById('wps').textContent=c.wifi_pass_set?'· saved':'';"
"document.getElementById('ats').textContent=c.auth_token_set?'· saved':'';"
"['auto_upload','auto_eject','tls_skip_verify','outbound_only'].forEach(k=>document.getElementById(k).checked=!!c[k]);"
"document.getElementById('btn_window_ms').value=c.btn_window_ms||500;"
"document.getElementById('idle_remind_min').value=c.idle_remind_min??15;"
"document.getElementById('admin_timeout_min').value=c.admin_timeout_min||10;"
"sr('b1',c.btn_single);sr('b2',c.btn_double);sr('b3',c.btn_triple);"
"const s=await(await fetch('/api/status')).json();"
"document.getElementById('diag').textContent='FW '+s.app_version+' ('+s.running_part+') · PSRAM free '+Math.round(s.psram_free/1024)+' KB · Heap '+Math.round(s.heap_free/1024)+' KB · IP '+(s.sta_connected?s.sta_ip:s.ap_ip);}"
"async function saveCfg(){const b={wifi_ssid:document.getElementById('wifi_ssid').value,wifi_pass:document.getElementById('wifi_pass').value,"
"hostname:document.getElementById('hostname').value,upload_url:document.getElementById('upload_url').value,"
"auth_header:document.getElementById('auth_header').value,auth_token:document.getElementById('auth_token').value,"
"auto_upload:document.getElementById('auto_upload').checked,auto_eject:document.getElementById('auto_eject').checked,"
"tls_skip_verify:document.getElementById('tls_skip_verify').checked,outbound_only:document.getElementById('outbound_only').checked,"
"btn_window_ms:+document.getElementById('btn_window_ms').value,idle_remind_min:+document.getElementById('idle_remind_min').value,"
"admin_timeout_min:+document.getElementById('admin_timeout_min').value,default_passthrough:true,"
"btn_single:gr('b1'),btn_double:gr('b2'),btn_triple:gr('b3')};"
"const r=await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(b)});"
"sm('m_cfg',r.ok?'Saved':'Save failed',!r.ok);if(r.ok)load();}"
"async function testConn(){sm('m_cfg','Testing…');const r=await fetch('/api/test_connection',{method:'POST'});const d=await r.json();sm('m_cfg',d.msg||('HTTP '+d.http_status),!d.ok);}"
"async function resetCfg(){if(!confirm('Reset all settings?'))return;await fetch('/api/config/reset',{method:'POST'});sm('m_cfg','Reset done');}"
"function doOta(){const f=document.getElementById('ota_file').files[0];if(!f){sm('m_ota','Select .bin',true);return;}"
"const x=new XMLHttpRequest();x.open('POST','/api/ota');"
"x.upload.onprogress=e=>{if(e.lengthComputable)sm('m_ota','Uploading '+Math.round(e.loaded*100/e.total)+'%…');};"
"x.onload=()=>sm('m_ota','Installed — rebooting…');x.onerror=()=>sm('m_ota','Failed',true);x.send(f);}"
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
                              bool *has_raw_mode, gl843_scan_mode_t *raw_mode)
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
    bool has_raw_mode = false;
    gl843_scan_mode_t raw_mode = GL843_MODE_SIMPLEX_300_COLOR;

    parse_scan_params(req, &side, &dpi, &color, &max_blocks, &do_eject, &passthrough, &do_upload,
                      &has_raw_mode, &raw_mode);

    esp_err_t rc = has_raw_mode
        ? scanner_app_cmd_scan(raw_mode, max_blocks, do_eject, passthrough, do_upload)
        : scanner_app_cmd_scan_profile(side, dpi, color, max_blocks, do_eject, passthrough, do_upload);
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

    parse_scan_params(req, &side, &dpi, &color, &max_blocks, &do_eject, &passthrough, NULL, NULL, NULL);

    gl843_scan_mode_t hw_mode = GL843_MODE_SIMPLEX_300_COLOR;
    esp_err_t rc = scanner_app_cmd_scan_stream(side, dpi, color, max_blocks, do_eject, passthrough, &hw_mode);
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
