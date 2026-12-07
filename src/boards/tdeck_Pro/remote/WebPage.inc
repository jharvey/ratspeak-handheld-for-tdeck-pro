R"rsweb(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<link rel="icon" href="data:,">
<title>RatSpeak setup</title>
<style>
:root{--bg:#f4f5f2;--card:#fff;--ink:#1c211e;--dim:#5f6963;--line:#d5dad6;--go:#1d6b4a;--goink:#fff;--bad:#a3261d}
@media(prefers-color-scheme:dark){:root{--bg:#141816;--card:#1e2421;--ink:#e8ece9;--dim:#9aa59f;--line:#37403b;--go:#4fb487;--goink:#0c1410;--bad:#f0857c}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.45 system-ui,sans-serif}
main{max-width:680px;margin:0 auto;padding:16px 16px 90px}
h1{font-size:1.25rem;margin:4px 0 2px}h2{font-size:1.05rem;margin:26px 0 8px}
p{margin:6px 0}.dim{color:var(--dim);font-size:.9rem}
.card{background:var(--card);border:1px solid var(--line);border-radius:10px;padding:12px;margin:8px 0}
.row{display:flex;gap:8px;align-items:center;flex-wrap:wrap}
.row>.grow{flex:1 1 150px;min-width:0}
.mono{font-family:ui-monospace,Consolas,monospace;font-size:.78rem;color:var(--dim);overflow-wrap:anywhere}
input[type=text]{width:100%;min-width:0;font:inherit;color:inherit;background:var(--bg);border:1px solid var(--line);border-radius:8px;padding:9px 10px}
button,.file{font:inherit;border:1px solid var(--line);background:var(--card);color:var(--ink);border-radius:8px;padding:8px 13px;min-height:42px;cursor:pointer;display:inline-block}
button.go{background:var(--go);border-color:var(--go);color:var(--goink)}
button.bad{color:var(--bad)}
button:disabled{opacity:.5}
:focus-visible{outline:3px solid var(--go);outline-offset:2px}
label.pick{display:flex;gap:10px;align-items:center;padding:7px 0}
label.pick input{width:20px;height:20px}
#msg{position:fixed;left:0;right:0;bottom:0;padding:12px 16px;background:var(--ink);color:var(--bg);text-align:center;display:none}
#msg.bad{background:var(--bad);color:#fff}
#pin{font-size:1.5rem;letter-spacing:.12em;text-align:center;max-width:230px}
[hidden]{display:none!important}
</style></head><body><main>
<section id="login">
<h1>RatSpeak setup</h1>
<p>Type the 8-digit code the radio shows. Everything sent is encrypted.</p>
<form id="lf" class="row"><input id="pin" type="text" inputmode="numeric" maxlength="12" autocomplete="off" placeholder="1234 5678" aria-label="Code"><button class="go">Open</button></form>
</section>
<section id="app" hidden>
<h1 id="who"></h1><p class="mono" id="addr"></p>
<div class="row"><button id="done">Finish</button><button id="reload">Reload</button></div>
<p class="dim">Changes are saved at once, on this radio. Other radios get your contacts and groups only when you share them.</p>
<h2>This radio's name</h2>
<div class="card row"><input id="myname" class="grow" type="text" maxlength="23" aria-label="Name of this radio"><button id="mysave" class="go">Save</button></div>
<p class="dim">Letters, digits and - _ . ' / only. Others see the new name when the radio next announces itself.</p>
<h2 id="ch">Contacts</h2><div id="cl"></div>
<div class="card"><p>Add a contact</p>
<div class="row"><input id="an" class="grow" type="text" maxlength="23" placeholder="Name"><input id="ah" class="grow" type="text" maxlength="40" placeholder="Address, 32 digits" autocapitalize="off" autocomplete="off" spellcheck="false"><button id="aadd" class="go">Add</button></div></div>
<h2 id="hh" hidden>Heard, not saved</h2><div id="hl"></div>
<h2 id="gh">Groups</h2><div id="gl"></div>
<div class="card"><p>New group</p><div class="row"><input id="gn" class="grow" type="text" maxlength="16" placeholder="Name, for example MyFam"><button id="gadd" class="go">Make</button></div></div>
<h2>Copy to another radio</h2>
<div class="card"><p>Save everything to a file here, then load that file on the other radio's page.</p>
<div class="row"><button id="exp">Save a file</button><label class="file" for="imp" tabindex="0">Load a file</label><input id="imp" type="file" accept=".json,application/json" hidden></div>
<label class="pick"><input id="impself" type="checkbox" checked><span>When loading, also add the radio the file came from</span></label>
<p class="dim">Loading only adds. Contacts and groups already here keep their names.</p></div>
</section>
</main><div id="msg" role="status"></div>
<script>
"use strict";
const $=i=>document.getElementById(i);
let K=null,S=null,mt=0,open=null,busy=Promise.resolve();
function say(t,bad){const m=$("msg");m.textContent=t;m.className=bad?"bad":"";m.style.display="block";clearTimeout(mt);mt=setTimeout(()=>m.style.display="none",bad?6000:2500)}
function el(tag,o,...kids){const e=document.createElement(tag);for(const k in o||{}){if(k==="cls")e.className=o[k];else if(k.startsWith("on"))e[k]=o[k];else if(k in e)e[k]=o[k];else e.setAttribute(k,o[k])}e.append(...kids);return e}
function out(t){K=null;$("app").hidden=true;$("login").hidden=false;if(t)say(t,true);$("pin").value="";$("pin").focus()}
// ChaCha20-Poly1305 (RFC 8439): pages without https have no crypto of the browser's own.
const u8=s=>new TextEncoder().encode(s);
function chacha(key,ctr,nonce){
  const k=new DataView(key.buffer,key.byteOffset),n=new DataView(nonce.buffer,nonce.byteOffset);
  const i=new Uint32Array(16);i.set([0x61707865,0x3320646e,0x79622d32,0x6b206574]);
  for(let j=0;j<8;j++)i[4+j]=k.getUint32(4*j,true);
  i[12]=ctr;for(let j=0;j<3;j++)i[13+j]=n.getUint32(4*j,true);
  const x=i.slice(),rot=(v,r)=>v<<r|v>>>32-r;
  const q=(a,b,c,d)=>{x[a]+=x[b];x[d]=rot(x[d]^x[a],16);x[c]+=x[d];x[b]=rot(x[b]^x[c],12);x[a]+=x[b];x[d]=rot(x[d]^x[a],8);x[c]+=x[d];x[b]=rot(x[b]^x[c],7)};
  for(let r=0;r<10;r++){q(0,4,8,12);q(1,5,9,13);q(2,6,10,14);q(3,7,11,15);q(0,5,10,15);q(1,6,11,12);q(2,7,8,13);q(3,4,9,14)}
  const o=new DataView(new ArrayBuffer(64));for(let j=0;j<16;j++)o.setUint32(4*j,x[j]+i[j]>>>0,true);
  return new Uint8Array(o.buffer)}
function crypt(key,nonce,d){const o=new Uint8Array(d.length);
  for(let p=0;p<d.length;p+=64){const b=chacha(key,1+p/64,nonce);for(let j=0;j<64&&p+j<d.length;j++)o[p+j]=d[p+j]^b[j]}return o}
function tag(key,nonce,ct){
  const k=chacha(key,0,nonce),le=(b,f,n)=>{let v=0n;for(let i=n-1;i>=0;i--)v=v<<8n|BigInt(b[f+i]);return v};
  const r=le(k,0,16)&0x0ffffffc0ffffffc0ffffffc0fffffffn,s=le(k,16,16),P=(1n<<130n)-5n;let a=0n;
  for(let p=0;p<ct.length;p+=16){const b=new Uint8Array(16);b.set(ct.subarray(p,p+16));a=(a+le(b,0,16)+(1n<<128n))*r%P}
  a=(a+(BigInt(ct.length)<<64n)+(1n<<128n))*r%P;a=(a+s)&((1n<<128n)-1n);
  const o=new Uint8Array(16);for(let i=0;i<16;i++){o[i]=Number(a&255n);a>>=8n}return o}
function seal(key,nonce,d){const c=crypt(key,nonce,d),o=new Uint8Array(c.length+16);o.set(c);o.set(tag(key,nonce,c),c.length);return o}
function unseal(key,nonce,d){const c=d.subarray(0,d.length-16),t=tag(key,nonce,c);let x=0;for(let i=0;i<16;i++)x|=t[i]^d[c.length+i];
  if(d.length<16||x)throw new Error("The answer was changed on the way");return crypt(key,nonce,c)}
function num(n){const o=new Uint8Array(12);new DataView(o.buffer).setUint32(4,n,true);return o}
async function send(path,headers,body){
  try{return await fetch("/api/"+path,{method:"POST",headers,body})}
  catch(e){throw new Error("The radio does not answer. Are you on the same WiFi, and is the page still open on it?")}}
const P25=2n**255n-19n,le=b=>{let v=0n;for(let i=b.length-1;i>=0;i--)v=v<<8n|BigInt(b[i]);return v};
function x25519(k,u){
  const s=new Uint8Array(k);s[0]&=248;s[31]=s[31]&127|64;
  const kk=le(s),x1=le(u)&((1n<<255n)-1n),m=(a,b)=>a*b%P25;
  let x2=1n,z2=0n,x3=x1,z3=1n,sw=0n;
  for(let t=254n;t>=0n;t--){const kt=kk>>t&1n;sw^=kt;if(sw){[x2,x3]=[x3,x2];[z2,z3]=[z3,z2]}sw=kt;
    const A=(x2+z2)%P25,AA=m(A,A),B=(x2-z2+P25)%P25,BB=m(B,B),E=(AA-BB+P25)%P25,C=(x3+z3)%P25,D=(x3-z3+P25)%P25,DA=m(D,A),CB=m(C,B);
    x3=m(DA+CB,DA+CB);z3=m(m(DA-CB+P25,DA-CB+P25),x1);x2=m(AA,BB);z2=m(E,AA+121665n*E)}
  if(sw){[x2,x3]=[x3,x2];[z2,z3]=[z3,z2]}
  let e=P25-2n,r=1n,b=z2;while(e>0n){if(e&1n)r=m(r,b);b=m(b,b);e>>=1n}
  r=m(x2,r);const o=new Uint8Array(32);for(let i=0;i<32;i++){o[i]=Number(r&255n);r>>=8n}return o}
const hex=b=>[...b].map(v=>v.toString(16).padStart(2,"0")).join(""),unhex=s=>Uint8Array.from(s.match(/../g),v=>parseInt(v,16));
async function hello(code){
  const mine=crypto.getRandomValues(new Uint8Array(32)),base=new Uint8Array(32);base[0]=9;
  const r=await send("hello",{"X-Rs":"1"},hex(x25519(mine,base)));if(!r.ok)throw new Error("The radio refused: "+r.status);
  const j=await r.json(),key=x25519(mine,unhex(j.p));
  for(let i=0;i<8;i++)key[i]^=code.charCodeAt(i);
  const ks=crypt(key,unhex(j.s),new Uint8Array(64));
  K={s:j.s,up:ks.slice(0,32),down:ks.slice(32),n:0}}
function api(what,data){const go=async()=>{
  if(!K)throw new Error("Logged out");
  const n=++K.n,k=K;
  const r=await send("x",{"X-S":k.s,"X-N":""+n,"Content-Type":"application/octet-stream"},seal(k.up,num(n),u8(what+"\n"+new URLSearchParams(data||{}))));
  if(r.status===401){out("Logged out: type the code again");throw new Error("Logged out")}
  if(r.status===403)throw new Error("Wrong code");
  if(!r.ok)throw new Error("The radio refused: "+r.status);
  const j=JSON.parse(new TextDecoder().decode(unseal(k.down,num(n),new Uint8Array(await r.arrayBuffer()))));
  if(j.err)throw new Error(j.err);return j};
  const p=busy.then(go,go);busy=p.catch(()=>{});return p}
async function doIt(what,data,ok){try{S=await api(what,data);draw();if(ok)say(ok);return true}catch(e){say(e.message,true);return false}}
const clean=(s,n)=>(s||"").normalize("NFD").replace(/[^A-Za-z0-9 _.'/-]/g,"").trim().slice(0,n).trim();
const nameOf=h=>{const c=S.contacts.find(c=>c.h===h);return c?c.n:h===S.self.h?S.self.n:h.slice(0,8)+".."};
const taken=(n,h)=>S.contacts.some(c=>c.h!==h&&c.n.toLowerCase()===n.toLowerCase());
async function saveContact(h,n,ok){
  n=clean(n,23);if(!n){say("Type a name first",true);return false}
  if(taken(n,h)&&!confirm("Another contact is already called "+n+". Use the name anyway?"))return false;
  return doIt("contact",{h,n},ok)}
function draw(){
  $("login").hidden=true;$("app").hidden=false;
  $("who").textContent=S.self.n;$("addr").textContent=S.self.h;document.title=S.self.n+" - RatSpeak setup";
  if(document.activeElement!==$("myname"))$("myname").value=S.self.n;
  $("ch").textContent="Contacts ("+S.contacts.length+" of "+S.maxc+")";
  $("gh").textContent="Groups ("+S.groups.length+" of "+S.maxg+")";
  const cl=$("cl");cl.replaceChildren();
  if(!S.contacts.length)cl.append(el("p",{cls:"dim"},"None yet."));
  for(const c of S.contacts.slice().sort((a,b)=>a.n.localeCompare(b.n))){
    const inp=el("input",{type:"text",maxLength:23,value:c.n,"aria-label":"Name of "+c.n,cls:"grow"});
    cl.append(el("div",{cls:"card"},el("div",{cls:"row"},el("div",{cls:"grow"},inp),
      el("button",{onclick:()=>saveContact(c.h,inp.value,"Saved")},"Rename"),
      el("button",{cls:"bad",onclick:()=>{const g=S.groups.filter(g=>g.m.includes(c.h)).map(g=>g.n);
        if(confirm("Delete "+c.n+"?"+(g.length?" Also taken out of: "+g.join(", ")+".":"")+" The messages stay."))doIt("contactdel",{h:c.h},"Deleted")}},"Delete")),
      el("p",{cls:"mono"},c.h)))}
  const hl=$("hl");hl.replaceChildren();$("hh").hidden=!S.heard.length;
  for(const c of S.heard){const inp=el("input",{type:"text",maxLength:23,value:clean(c.n,23),"aria-label":"Name for "+c.h,cls:"grow"});
    hl.append(el("div",{cls:"card"},el("div",{cls:"row"},el("div",{cls:"grow"},inp),el("button",{onclick:()=>saveContact(c.h,inp.value,"Saved as a contact")},"Save as contact")),el("p",{cls:"mono"},c.h)))}
  const gl=$("gl");gl.replaceChildren();
  if(!S.groups.length)gl.append(el("p",{cls:"dim"},"None yet."));
  for(const g of S.groups){
    const inp=el("input",{type:"text",maxLength:16,value:g.n,"aria-label":"Name of group "+g.n,cls:"grow"});
    const card=el("div",{cls:"card"},el("div",{cls:"row"},el("div",{cls:"grow"},inp),
      el("button",{onclick:()=>{const n=clean(inp.value,16);if(!n)return say("Type a name first",true);doIt("group",{id:g.id,n},"Saved")}},"Rename"),
      el("button",{cls:"bad",onclick:()=>{if(confirm("Delete the group "+g.n+" from this radio? The contacts stay."))doIt("groupdel",{id:g.id},"Deleted")}},"Delete")));
    card.append(el("p",{},g.m.length?g.m.map(nameOf).join(", "):"Nobody in it yet."));
    if(open!==g.id)card.append(el("button",{onclick:()=>{open=g.id;draw()}},"Members"));
    else{
      const all=[...g.m,...S.contacts.map(c=>c.h).filter(h=>!g.m.includes(h))];
      const boxes=all.map(h=>el("input",{type:"checkbox",checked:g.m.includes(h),value:h}));
      boxes.forEach((b,i)=>card.append(el("label",{cls:"pick"},b,el("span",{},nameOf(all[i])))));
      if(!all.length)card.append(el("p",{cls:"dim"},"Add contacts first."));
      card.append(el("div",{cls:"row"},el("button",{cls:"go",onclick:async()=>{
        const m=boxes.filter(b=>b.checked).map(b=>b.value);
        if(m.length>S.maxm)return say("A group holds "+S.maxm+" members",true);
        open=null;if(!await doIt("group",{id:g.id,n:g.n,m:m.join(",")},"Saved")){open=g.id}}},"Save members"),
        el("button",{onclick:()=>{open=null;draw()}},"Cancel")))}
    gl.append(card)}
}
function exportFile(){
  const j=JSON.stringify({ratspeak:1,self:S.self,contacts:S.contacts,groups:S.groups},null,1);
  const a=el("a",{href:URL.createObjectURL(new Blob([j],{type:"application/json"})),download:"ratspeak-"+S.self.n.replace(/[^A-Za-z0-9]+/g,"_")+".json"});
  document.body.append(a);a.click();a.remove();setTimeout(()=>URL.revokeObjectURL(a.href),9000)}
function freeName(n,cap,used){
  n=clean(n,cap);const has=x=>used.some(u=>u.toLowerCase()===x.toLowerCase());
  if(!has(n))return n;
  const m=/^(my)(?=[ A-Z])(.+)$/i.exec(n);
  if(m&&/^[mM][yY]/.test(n)){const y=((n[1]==="Y"?"YOUR":n[0]==="M"?"Your":"your")+m[2]).slice(0,cap);if(!has(y))return y}
  for(let i=2;i<99;i++){const x=n.slice(0,cap-3).trim()+" "+i;if(!has(x))return x}
  return n}
async function importFile(file){
  const hex=/^[0-9a-f]{32}$/,gid=/^[0-9a-f]{8}$/;let d;
  try{d=JSON.parse(await file.text())}catch(e){return say("That is not a file from this page",true)}
  if(!d||d.ratspeak!==1||!Array.isArray(d.contacts)||!Array.isArray(d.groups)||!d.self||!hex.test(d.self.h))return say("That is not a file from this page",true);
  const me=S.self.h,withSelf=$("impself").checked&&d.self.h!==me;
  let nc=0,ng=0,skip=0;
  const list=d.contacts.concat(withSelf?[d.self]:[]);
  try{
    for(const c of list){
      if(!c||!hex.test(c.h)||c.h===me||S.contacts.some(x=>x.h===c.h))continue;
      const n=freeName(String(c.n||""),23,S.contacts.map(x=>x.n));
      if(!n||S.contacts.length>=S.maxc){skip++;continue}
      S=await api("contact",{h:c.h,n});nc++;say("Contacts: "+nc)}
    for(const g of d.groups){
      if(!g||!gid.test(g.id)||!Array.isArray(g.m)){skip++;continue}
      const old=S.groups.find(x=>x.id===g.id);
      let m=g.m.filter(h=>hex.test(h)&&h!==me);
      if(withSelf)m.push(d.self.h);
      m=[...new Set([...(old?old.m:[]),...m])];
      if(m.length>S.maxm||(!old&&S.groups.length>=S.maxg)){skip++;continue}
      if(old&&m.length===old.m.length)continue;
      const n=old?old.n:freeName(String(g.n||""),16,S.groups.map(x=>x.n));
      if(!n){skip++;continue}
      S=await api("group",{id:g.id,n,m:m.join(",")});ng++}
    draw();say(nc+" contacts and "+ng+" groups added"+(skip?", "+skip+" did not fit or were not readable":""))
  }catch(e){say(e.message,true);if(K)draw()}}
async function login(code){
  try{await hello(code);S=await api("state");draw()}
  catch(e){K=null;say(e.message,true)}}
$("lf").onsubmit=e=>{e.preventDefault();const p=$("pin").value.replace(/\D/g,"");if(p.length===8)login(p);else say("The code has 8 digits",true)};
$("reload").onclick=()=>doIt("state");
$("done").onclick=async()=>{try{await api("close")}catch(e){}out();say("Closed. The radio's page is off.")};
$("mysave").onclick=()=>{const n=clean($("myname").value,23);if(!n)return say("Type a name first",true);doIt("name",{n},"Saved")};
$("aadd").onclick=async()=>{const h=$("ah").value.replace(/\s/g,"").toLowerCase();
  if(!/^[0-9a-f]{32}$/.test(h))return say("An address is 32 digits, 0-9 and a-f",true);
  if(await saveContact(h,$("an").value,"Added")){$("an").value=$("ah").value=""}};
$("gadd").onclick=async()=>{const n=clean($("gn").value,16);if(!n)return say("Type a name first",true);
  if(S.groups.some(g=>g.n.toLowerCase()===n.toLowerCase())&&!confirm("There is already a group "+n+". Make another?"))return;
  const had=S.groups.map(g=>g.id);if(await doIt("group",{n},"Made")){$("gn").value="";const g=S.groups.find(g=>!had.includes(g.id));if(g){open=g.id;draw()}}};
$("exp").onclick=exportFile;
$("imp").onchange=e=>{const f=e.target.files[0];e.target.value="";if(f)importFile(f)};
document.querySelector("label.file").onkeydown=e=>{if(e.key==="Enter"||e.key===" "){e.preventDefault();$("imp").click()}};
const hp=/^#(\d{8})$/.exec(location.hash);
if(hp){history.replaceState(null,"","/");login(hp[1])}else $("pin").focus();
</script></body></html>
)rsweb"
