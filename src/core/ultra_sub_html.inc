// Browser page of ultra_sub_text.h: works offline, no external files. Included inside namespace UltraBits.
// D+ Ion, standalone. The data script is written between pageHead and pageTail.
static const char pageHead[] = R"HTML(<!doctype html>
<html lang="de"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Signal</title>
<style>
:root{color-scheme:dark;--tile:#101d29;--sel:#103450;--a:#71cbff;--b:#b2baff;--text:#f3f7ff;--muted:#a6b9cb;--line:#263847;--pad:22px}
*{box-sizing:border-box;min-width:0}
body{margin:auto;max-width:1176px;padding:30px 28px 48px;background:#060c12;color:var(--text);font:16px/1.45 system-ui,sans-serif;font-variant-numeric:tabular-nums;overflow-wrap:anywhere}
.bar,header,.nav{display:flex;align-items:center;flex-wrap:wrap;gap:10px}
header{color:var(--a);font-weight:600;font-size:15px}
header span{margin-left:auto;font-weight:400}
h1,h2,p,dl,dd,pre{margin:0}
h1{font-size:clamp(26px,4vw,38px);line-height:1.2;letter-spacing:-.025em;margin:14px 0 22px}
h2{font-size:21px;font-weight:630}
section,.pk{background:var(--tile);border:1px solid #21313f;border-radius:18px;padding:var(--pad)}
#facts{display:grid;grid-template-columns:repeat(4,1fr);gap:16px;margin-bottom:24px}
dt,.muted,p,.nav,#legend{color:var(--muted);font-size:14px}
dd{font-size:18px;font-weight:550;margin-top:3px}
#facts div:first-child dd,.on,.pk b{color:var(--a)}
.off,#rtl{color:var(--b)}
#facts small{display:block;font-size:14px;font-weight:400;color:var(--muted)}
#wavebox{margin-bottom:24px}
#legend{display:flex;gap:14px;margin-left:10px}
#legend span:before{content:"";display:inline-block;width:14px;height:3px;border-radius:2px;background:currentColor;vertical-align:middle;margin-right:6px}
#where,.pk button,.nav div:last-child{margin-left:auto}
canvas{display:block;width:100%;height:208px;touch-action:none;cursor:grab;background:#08131d;border-radius:10px;margin:16px 0 10px}
canvas:active{cursor:grabbing}
button{background:#1c3347;color:var(--a);border:0;border-radius:10px;padding:0 14px;height:44px;font:600 15px system-ui;cursor:pointer}
button:hover{background:#264763}button:active{background:var(--sel)}
:focus-visible{outline:2px solid var(--a);outline-offset:2px}
.nav{gap:8px}.nav div{display:flex;gap:5px}.nav button{min-width:44px}
.zoom{font-size:23px;padding:0}
#wavebox p{margin-top:12px}
main{display:grid;grid-template-columns:1.62fr 1fr;gap:24px;align-items:start}
main h2{margin-bottom:12px}
.pk{margin-bottom:12px;padding-block:16px;content-visibility:auto;contain-intrinsic-size:auto 160px}
.pk b{font-size:18px}.pk span{color:var(--muted);font-size:15px}
.mono,pre,td{font:16px/1.55 Consolas,ui-monospace,monospace}
.mono{display:grid;grid-template-columns:48px 1fr;margin-top:10px}
.mono strong{font:500 14px/1.7 system-ui;color:var(--muted)}
.mono:last-child{color:var(--b)}
pre{white-space:pre-wrap}
.tab{max-height:418px;overflow:auto;padding:0;scrollbar-color:#42617a transparent}
table{border-spacing:0;width:100%;table-layout:fixed}
td,th{padding:6px 12px;text-align:right}
th{position:sticky;top:0;background:#1b3042;font-size:14px;padding-block:12px}
td:first-child,th:first-child{color:var(--muted);text-align:center;width:20%}
td:nth-child(2){color:var(--a)}td:last-child{color:var(--b)}
tr:nth-child(even){background:#ffffff05}tr:hover{background:var(--sel)}
#th{font-size:17px;line-height:30px}
#counts{font-weight:400;margin-left:8px}
#info dt:empty{display:none}
td div{white-space:pre;line-height:32px;content-visibility:auto;contain-intrinsic-height:auto 8192px}
@media(max-width:400px){#counts{display:block;margin:3px 0 0}}
footer,#rtlbox{margin-top:24px}
footer h2,#rtlbox h2{font-size:18px;margin-bottom:10px}
#info{display:flex;gap:6px 26px;flex-wrap:wrap}
#info dd{font-size:15px;font-weight:400}
#info div:last-child{width:100%;margin-top:8px}
@media(max-width:840px){
:root{--pad:16px}body{padding:20px 16px 32px}
#facts{grid-template-columns:1fr 1fr}main{grid-template-columns:100%}
}
@media(max-width:560px){
:root{--pad:13px}body{padding-inline:12px}
header,header span{font-size:13px}h1{margin:10px 0 18px}
#facts{gap:12px;margin-bottom:18px}dd{font-size:16px}
#where{width:100%;margin:0}.bar{gap:5px 9px}
#legend{margin-left:auto}canvas{height:166px;margin-top:10px}
.nav button{padding:0 9px}.nav div:last-child{flex:1}.nav div:last-child button{flex:auto}
.nav div{gap:4px}.nav{gap:6px}
.pk b{font-size:16px}.pk span{font-size:13px}.pk button{font-size:14px;padding:0 10px}
.mono{grid-template-columns:40px 1fr;font-size:15px}
td,th{padding-inline:6px}
}
@media(max-width:370px){.nav div,.nav div:last-child{flex:1 0 100%}.nav button{flex:1}}
td{vertical-align:top}td:has(div){padding-block:0}
main:has(>div:only-child){grid-template-columns:100%}
</style></head><body>
<header><svg width="28" height="24" viewBox="0 0 28 24" aria-hidden="true"><path d="M1 13H6V5H11V20H17V3H22V13H27" stroke="currentColor" stroke-width="2.5" stroke-linejoin="round" fill="none"/></svg>Liri Spark · Sub-GHz<span class="muted" id="made"></span></header>
<h1 id="name"></h1>
<dl id="facts"></dl>
<section id="wavebox">
<div class="bar"><h2>Verlauf</h2><div id="legend"><span class="on" id="high">An</span><span class="off" id="low">Aus</span></div><span id="where" class="muted"></span></div>
<canvas id="cv" tabindex="0" aria-label="Pulse als Bild"></canvas>
<div class="nav"><div><button class="zoom" id="in" aria-label="Grösser">+</button><button class="zoom" id="out" aria-label="Kleiner">−</button><button id="all">Alles</button></div>
<div><button id="prev" aria-label="Teil zurück">‹ Zurück</button><button id="next" aria-label="Teil vor">Vor ›</button></div></div>
<p>Mit Mausrad oder zwei Fingern zoomen, zum Verschieben ziehen. Beim Zoomen erscheinen die Bits.</p>
</section>
<main><div><h2>Pakete <span class="muted" id="counts"></span></h2><div id="packs"></div></div>
<div id="timebox"><h2 id="th">Zeiten</h2><section class="tab" id="scroll"><table><thead><tr><th>Nr.</th><th class="on" id="plus">An · µs</th><th class="off" id="minus">Aus · µs</th></tr></thead><tbody id="tb"></tbody></table></section></div></main>
<footer><h2>Signaldetails</h2><section><dl id="info"></dl></section></footer>
<div id="rtlbox"><h2>rtl_433 <span class="muted"> · SDR-Stick am PC</span></h2><section><pre id="rtl"></pre></section></div>
)HTML";
static const char pageTail[] = R"HTML(<script>
"use strict";
const $=i=>document.getElementById(i),S=D.seg,N=S.length,T=new Float64Array(N+1);
for(let i=0;i<N;i++)T[i+1]=T[i]+Math.abs(S[i]);
const total=T[N],de=(v,d)=>v.toFixed(d).replace(".",",");
const time=us=>us<1000?de(us,0)+" \u00b5s":us<1e6?de(us/1000,1)+" ms":de(us/1e6,2)+" s";
const letter=g=>{let s="";for(let v=g+1;v>0;v=Math.floor((v-1)/26))s=String.fromCharCode(65+(v-1)%26)+s;return s};
const find=t=>{let a=0,b=N;while(a+1<b){const m=(a+b)>>1;if(T[m]<=t)a=m;else b=m}return a};
document.title=D.name;$("name").textContent=D.name;
const el=t=>document.createElement(t);
function fact(k,v,sub="",id="facts"){
  const d=el("div"),a=el("dt"),b=el("dd");a.textContent=k;b.textContent=v;
  if(sub){const t=el("small");t.textContent=sub;b.append(t)}
  d.append(a,b);$(id).append(d);
}
$("made").textContent=D.made;
$("made").title="Umgewandelt";
fact("Frequenz",de(D.hz/1e6,3)+" MHz");
fact("Modulation",D.fsk?"2-FSK":"OOK",D.fsk?(D.dev?"Hub ±"+de(D.dev/1000,2)+" kHz":"Oberer / unterer Ton"):"Träger an / aus");
fact("Kodierung",D.codeName);
if(N)fact("Dauer",time(total),Math.ceil(N/2)+" Impulse");
if(D.fsk){
  $("high").textContent="Oben";$("low").textContent="Unten";
  $("plus").textContent="Oben · µs";$("minus").textContent="Unten · µs";
}
const good=D.parts.filter(p=>p[2]>=0).length;
if(good)$("counts").textContent=good+" mit Bits · "+D.groups.length+" verschieden"+(D.pause?" · Pause "+time(D.pause):"");
D.rows.forEach(r=>fact("",r,"","info"));
fact("Quelle",D.source,"","info");
// position of every bit of one part: [start, end]
function bitTimes(p){
  const [f,n,g,lead,phase]=p,o=[];if(g<0)return o;
  const end=f+n;
  if(D.code<3){
    const m=D.code==1?(n+1)>>1:n>>1;
    for(let k=lead;k<m;k++){const i=f+2*k;o.push(D.code==1&&D.pair==2?[T[i-1],T[i+1]]:[T[i],T[Math.min(i+2,end)]])}
    return o;
  }
  const u=[];
  for(let i=f;i<end;i++){
    const d=Math.abs(S[i])+(S[i]>0?-D.bias:D.bias),q=d/D.t;let k=q>64.4?0:Math.round(q);
    if(D.code==3)k=Math.min(2,Math.max(1,k));
    else if(k<1||Math.abs(q-k)>Math.min(.42,.27+.012*k))k=1;
    for(let j=0;j<k;j++)u.push([T[i]+(T[i+1]-T[i])*j/k,T[i]+(T[i+1]-T[i])*(j+1)/k]);
  }
  if(D.code==4)return u;
  if(phase)u.unshift([T[f]-D.t,T[f]]);
  if(u.length&1)u.push([T[end],T[end]+D.t]);
  for(let i=0;i+1<u.length;i+=2)o.push([u[i][0],u[i+1][1]]);
  return o;
}
const cache=new Map(),bitsOf=i=>{if(!cache.has(i))cache.set(i,bitTimes(D.parts[i]));return cache.get(i)};
let v0=0,span=total||1,part=0;
const cv=$("cv"),cx=cv.getContext("2d"),css=n=>getComputedStyle(document.documentElement).getPropertyValue(n);
const A=css("--a"),B=css("--b"),TXT=css("--text"),MUT=css("--muted");
function setView(a,s){span=Math.min(total,Math.max(200,s));v0=Math.min(total-span,Math.max(0,a));requestAnimationFrame(draw)}
function draw(){
  const w=cv.clientWidth,h=cv.clientHeight,r=devicePixelRatio||1;
  if(cv.width!=Math.round(w*r)||cv.height!=Math.round(h*r)){cv.width=Math.round(w*r);cv.height=Math.round(h*r)}
  cx.setTransform(r,0,0,r,0,0);cx.clearRect(0,0,w,h);
  const X=t=>(t-v0)/span*w,hi=36,lo=h-68,v1=v0+span;
  cx.font="600 13px system-ui";cx.textBaseline="middle";
  cx.fillStyle="#1b3142";
  for(let j=1;j<8;j++)cx.fillRect(Math.round(w*j/8),0,1,h-28);
  for(const y of [hi,(hi+lo)/2,lo])cx.fillRect(0,y,w,1);
  D.parts.forEach((p,i)=>{
    const a=T[p[0]],b=T[p[0]+p[1]];if(b<v0||a>v1)return;
    const xa=X(a),xb=X(b);cx.fillStyle=i==part?"#18426266":"#10345033";cx.fillRect(xa,0,Math.max(1,xb-xa),lo+34);
    if(xb-xa>16){cx.fillStyle=p[2]<0?MUT:TXT;cx.textAlign="left";cx.fillText(p[2]<0?"\u2013":letter(p[2]),Math.max(8,xa+6),16)}
  });
  const i0=find(v0),i1=find(v1);
  if(i1-i0>w*1.5){
    cx.fillStyle=A;let i=i0;
    for(let x=0;x<w;x++){
      const a=v0+span*x/w,b=v0+span*(x+1)/w;let on=0;
      while(i<N&&T[i+1]<=a)i++;
      for(let k=i;k<N&&T[k]<b;k++)if(S[k]>0)on+=Math.min(b,T[k+1])-Math.max(a,T[k]);
      const y=(lo-hi)*on/(b-a);if(on)cx.fillRect(x,lo-Math.max(1,y),1,Math.max(1,y));
    }
  }else{
    cx.strokeStyle="#80b8eb";cx.lineWidth=w<500?1.2:1.6;cx.beginPath();
    for(let i=i0;i<=i1&&i<N;i++){const y=S[i]>0?hi:lo;if(i==i0)cx.moveTo(X(T[i]),y);else cx.lineTo(X(T[i]),y);cx.lineTo(X(T[i+1]),y)}
    cx.stroke();
    for(let i=i0;i<=i1&&i<N;i++){
      const x=X(T[i]),dx=X(T[i+1])-x,on=S[i]>0;
      if(on){cx.fillStyle="#71cbff19";cx.fillRect(x,hi,dx,lo-hi)}
      cx.fillStyle=on?A:B;cx.fillRect(x,(on?hi:lo)-1.5,dx,3);
    }
    cx.font="bold 14px Consolas,monospace";cx.textAlign="center";
    D.parts.forEach((p,i)=>{
      const a=T[p[0]],b=T[p[0]+p[1]];if(p[2]<0||b<v0||a>v1)return;
      const tx=D.groups[p[2]].bits;if(!tx.length||(b-a)/tx.length/span*w<9)return;
      const bt=bitsOf(i);
      bt.forEach((q,k)=>{if(q[1]<v0||q[0]>v1)return;const x=X((q[0]+q[1])/2);cx.fillStyle=tx[k]=="?"?"#ffbf83":TXT;cx.fillText(tx[k]||"",x,lo+23);
        cx.fillStyle=B;cx.fillRect(X(q[0]),lo+8,1,6)});
    });
  }
  cx.font="13px system-ui";cx.fillStyle=MUT;cx.textAlign="left";cx.fillText(time(v0),9,h-14);cx.textAlign="right";cx.fillText(time(v1),w-9,h-14);
  cx.textAlign="center";const ticks=w>560?4:2;
  for(let j=1;j<ticks;j++)cx.fillText(time(v0+j*span/ticks),w*j/ticks,h-14);
  $("where").textContent="Teil "+(part+1)+" von "+D.parts.length+" · Ausschnitt "+time(span);
}
function show(i,zoom){
  if(!D.parts.length)return;
  part=(i+D.parts.length)%D.parts.length;const p=D.parts[part],a=T[p[0]],b=T[p[0]+p[1]];
  $("th").textContent="Zeiten \u00b7 Teil "+(part+1)+" von "+D.parts.length+(p[2]<0?", ohne Bits":", Paket "+letter(p[2]));
  // Large tables use blocks of searchable text to avoid hundreds of thousands of DOM rows.
  let s="";
  if(p[1]>4096){
    for(let k=0;k<p[1];k+=512){
      const cols=[[],[],[]];
      for(let j=k;j<Math.min(p[1],k+512);j+=2){
        const x=p[0]+j;cols[0].push(j/2+1);cols[1].push(S[x]);cols[2].push(x+1<N?-S[x+1]:" ");
      }
      s+="<tr>"+cols.map(c=>"<td><div>"+c.join("\n")+"</div></td>").join("")+"</tr>";
    }
  }else for(let k=0;k<p[1];k+=2){const x=p[0]+k;s+="<tr><td>"+(k/2+1)+"</td><td>"+S[x]+"</td><td>"+(x+1<N?-S[x+1]:"")+"</td></tr>"}
  $("tb").innerHTML=s;
  if(zoom)setView(a-(b-a)*.04,(b-a)*1.08);else draw();
}
if(N){
  const zoom=(f,x)=>{const c=v0+span*x;const s=Math.min(total,Math.max(200,span*f));setView(c-s*x,s)};
  $("in").onclick=()=>zoom(.5,.5);$("out").onclick=()=>zoom(2,.5);$("all").onclick=()=>setView(0,total);
  $("prev").onclick=()=>show(part-1,true);$("next").onclick=()=>show(part+1,true);
  cv.addEventListener("wheel",e=>{e.preventDefault();zoom(Math.exp(e.deltaY*.0015),e.offsetX/cv.clientWidth)},{passive:false});
  cv.addEventListener("keydown",e=>{const k={ArrowLeft:-.2,ArrowRight:.2}[e.key];if(k){setView(v0+span*k,span);e.preventDefault()}else if(e.key=="+")zoom(.5,.5);else if(e.key=="-")zoom(2,.5)});
  const f=new Map();let base=null;
  const start=()=>{const x=[...f.values()];base=x.length?{x:x.reduce((a,b)=>a+b)/x.length,d:x.length>1?Math.max(12,Math.abs(x[0]-x[1])):0,v0,span}:null};
  cv.addEventListener("pointerdown",e=>{cv.setPointerCapture(e.pointerId);f.set(e.pointerId,e.offsetX);start()});
  cv.addEventListener("pointermove",e=>{
    if(!f.has(e.pointerId)||!base)return;f.set(e.pointerId,e.offsetX);
    const x=[...f.values()],m=x.reduce((a,b)=>a+b)/x.length,w=cv.clientWidth;
    const s=base.d&&x.length>1?Math.min(total,Math.max(200,base.span*base.d/Math.max(12,Math.abs(x[0]-x[1])))):base.span;
    setView(base.v0+base.span*base.x/w-s*m/w,s)});
  for(const n of["pointerup","pointercancel"])cv.addEventListener(n,e=>{f.delete(e.pointerId);start()});
  addEventListener("resize",draw);
  const first=D.parts.findIndex(p=>p[2]==0);show(first<0?0:first,first>=0);
}else{$("wavebox").remove();$("timebox").remove()}
const hex=(b,c)=>{if(c)b=b.slice(0,-1);let o="";for(let i=0;i<b.length;i+=4){const q=b.slice(i,i+4).padEnd(4,"0");o+=(i&&i%8==0?" ":"")+(q.includes("?")?"?":parseInt(q,2).toString(16).toUpperCase())}return o};
D.groups.forEach((g,i)=>{
  const d=document.createElement("div"),h=document.createElement("div"),b=document.createElement("b"),n=document.createElement("span");
  d.className="pk";h.className="bar";b.textContent="Paket "+letter(i);n.textContent=g.n+"× · "+g.bits.length+" Bit"+(g.unsure?", "+g.unsure+" unsicher":"");h.append(b,n);
  if(N){const z=document.createElement("button");z.textContent="Zeigen";z.onclick=()=>{show(D.parts.findIndex(p=>p[2]==i),true);cv.scrollIntoView({block:"center"})};h.append(z)}
  const t=(k,v)=>{const e=document.createElement("div");e.className="mono";const l=el("strong"),u=el("div");l.textContent=k;u.textContent=v;e.append(l,u);d.append(e)};
  d.append(h);t("Bits",g.bits.replace(/(.{4})(?=.)/g,"$1 "));t("Hex",hex(g.bits,g.close)+(g.close?"  (ohne letztes Bit, meist nur Schlusspuls)":g.bits.length%4?"  (rechts mit 0 aufgef\u00fcllt)":""));
  $("packs").append(d)});
const note=document.createElement("p");note.className="muted";
note.textContent=D.groups.length?(N?"Die Bits sind aus den Zeiten berechnet. ? = nicht eindeutig. 0 und 1 k\u00f6nnen je nach Ger\u00e4t vertauscht gemeint sein.":"Diese Datei enth\u00e4lt das Protokoll statt der Zeiten."):"Kein Takt passt sicher zu den Zeiten. Darum gibt es hier nur die Zeiten, keine geratenen Bits.";
$("packs").append(note);
if(D.rtl)$("rtl").textContent=D.rtl;else $("rtlbox").remove();
</script></body></html>
)HTML";
