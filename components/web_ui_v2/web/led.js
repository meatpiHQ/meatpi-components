/* web_ui_v2: the Status LED page as an on-demand chunk (2026-12-15).
   Loaded by index.html's PAGES.led stub from /ui/led.js (embedded, gzipped;
   web_ui_v2/CMakeLists.txt minifies it with rjsmin) the first time the page
   opens. A classic script: it shares the page's global scope (h, page, card,
   banner, api, tryGet, store, toast, modal, confirmModal, switchCtl, ic, conn)
   and registers PAGES.__led.
   The firmware side (led_manager README, "Status table"): the `status` array
   of led_manager settings (rows: name, when, r, g, b, mode; the first row
   whose `when` holds is shown), GET /api/led (what the LED shows, which row
   holds, rows whose condition does not parse), POST /api/led/try (a colour
   for a few seconds), GET /api/events/status (the statuses and their labels:
   a status an add-on registers appears on its own). */
(()=>{
const CSS=`/* Status LED page (2026-12-15) */
.led-sw{display:inline-block;flex:0 0 auto;width:22px;height:22px;border-radius:50%;background:var(--c,#888);box-shadow:0 0 8px 1px var(--c,#888);border:1px solid rgba(0,0,0,.25)}
.led-sw.big{width:36px;height:36px;box-shadow:0 0 12px 2px var(--c,#888)}
.led-sw.m-off{opacity:.15;box-shadow:none}
.led-sw.m-blink_slow{animation:led-b 1s steps(1,end) infinite}
.led-sw.m-blink_fast{animation:led-b .26s steps(1,end) infinite}
.led-sw.m-breathe{animation:led-br 4s ease-in-out infinite}
@keyframes led-b{0%{opacity:1}50%{opacity:.12}}
@keyframes led-br{0%{opacity:.12}25%{opacity:1}50%{opacity:.12}100%{opacity:.12}}
@media (prefers-reduced-motion:reduce){.led-sw.m-blink_slow,.led-sw.m-blink_fast,.led-sw.m-breathe{animation:none}}
.led-live{display:flex;gap:14px;align-items:center;flex-wrap:wrap}
.led-live .sw{width:52px;display:flex;justify-content:center}
.led-live .tx{flex:1;min-width:220px}.led-live .big-t{font-size:17px;font-weight:700;margin-bottom:3px}
.led-live .why{font-size:13.5px;color:var(--text-2)}.led-live .rgb{font-family:var(--mono);font-size:12px;color:var(--text-3);margin-top:4px}
.led-row{border:1px solid var(--border);border-radius:10px;background:var(--surface);padding:12px 14px;margin-bottom:10px}
.led-row.on{border-color:var(--primary);box-shadow:0 0 0 2px var(--primary-tint)}
.led-row.bad{border-color:var(--danger)}
.led-top{display:flex;gap:8px;align-items:center;flex-wrap:wrap}
.led-top .no{font-weight:700;color:var(--text-3);min-width:22px}
.led-top input.nm{flex:1;min-width:150px;max-width:300px;font-weight:600}
.led-top .sp{flex:1}
.led-now{font-size:11.5px;font-weight:700;color:var(--primary);text-transform:uppercase;letter-spacing:.04em}
.led-sum{margin:8px 0 6px;font-size:13.5px;color:var(--text-2)}
.led-look{display:flex;gap:10px;align-items:center;flex-wrap:wrap;margin-top:8px}
.led-look input[type=color]{width:46px;height:32px;padding:2px;border-radius:7px;cursor:pointer}
.led-look select{width:auto}
.led-cond{margin-top:8px;border-top:1px dashed var(--border);padding-top:8px}
.led-cl{display:flex;gap:6px;align-items:center;flex-wrap:wrap;margin-bottom:6px}
.led-cl select{width:auto;max-width:260px}.led-cl .and{font-size:11.5px;font-weight:700;color:var(--text-3);min-width:30px}
.led-cond textarea{width:100%;min-height:90px;font-family:var(--mono);font-size:12.5px;box-sizing:border-box}
.led-err{margin-top:6px;font-size:12.5px;color:var(--danger)}
.led-bar{display:flex;gap:8px;align-items:center;flex-wrap:wrap;margin-top:12px}
.led-bar .sp{flex:1}
.led-idle{display:grid;grid-template-columns:repeat(auto-fit,minmax(240px,1fr));gap:14px;align-items:center}
.led-idle label{display:flex;gap:8px;align-items:center;flex-wrap:wrap;font-size:13px;color:var(--text-2)}`;
document.head.append(h("style",{},CSS));

const MODES=[["solid","Solid"],["blink_slow","Slow blink"],["blink_fast","Fast blink"],["breathe","Breathe"],["off","Off"]];
const MODE_TXT=Object.fromEntries(MODES);
const IDLE_MODES=[["solid","Solid"],["blink_slow","Slow blink"],["off","Off"]];
const MAX_ROWS=8;
const cond=(id,on)=>({value:"${status."+id+"}",op:"==",val:on});
/* the firmware's own defaults (led_manager_settings.c): Restore defaults */
const DEFAULTS=()=>[
  {name:"Online",when:[cond("wifi",true),cond("vpn",true)],r:0,g:255,b:0,mode:"solid"},
  {name:"Wi-Fi, no VPN",when:[cond("wifi",true)],r:255,g:100,b:0,mode:"blink_slow"},
  {name:"USB device",when:[cond("usb",true)],r:0,g:255,b:0,mode:"blink_slow"},
  {name:"Offline",when:[],r:255,g:0,b:0,mode:"blink_fast"}];
const hex=(r,g,b)=>"#"+[r,g,b].map(v=>Math.max(0,Math.min(255,v|0)).toString(16).padStart(2,"0")).join("");
const unhex=s=>[1,3,5].map(i=>parseInt(s.slice(i,i+2),16));
/* a `when` the friendly editor can show: ${status.<id>} == true|false only */
const friendly=when=>{
  if(!Array.isArray(when))return null;
  const out=[];
  for(const c of when){
    const m=c&&typeof c.value==="string"&&/^\$\{status\.([a-z0-9_]+)\}$/.exec(c.value);
    if(!m||c.op!=="=="||typeof c.val!=="boolean"||Object.keys(c).length!==3)return null;
    out.push({id:m[1],on:c.val});}
  return out;};
const toWhen=list=>list.map(c=>cond(c.id,c.on));

/* a round swatch that shows a colour and a mode with a CSS animation */
function swatch(big){
  const el=h("span",{class:"led-sw"+(big?" big":"")});
  el.set=(r,g,b,mode)=>{
    el.className="led-sw"+(big?" big":"")+" m-"+mode;
    el.style.setProperty("--c","rgb("+r+","+g+","+b+")");};
  return el;
}

PAGES.__led=async(view)=>{
  const p=page(view,null,"Status LED","What the LED on the WiCAN shows, and why");
  const [sts0,led0,cfg0]=await Promise.all([tryGet("/api/events/status"),tryGet("/api/led"),tryGet("/api/settings/led_manager")]);
  if(!cfg0){p.append(banner("crit","alert","The LED settings could not be read. Reload the page."));return null;}
  if(!Array.isArray(cfg0.status)){
    p.append(banner("warn","alert","This firmware has no status table for the LED yet. Update the firmware to use this page."));
    return null;}
  const sts=Array.isArray(sts0)?sts0:[];
  let led=led0||{};
  const cfg=JSON.parse(JSON.stringify(cfg0));
  delete cfg.degraded;delete cfg.pending_reboot;
  /* the staged copy wins: a person who left and came back sees their edits */
  const was=store.pending.get("led_manager");
  if(was)Object.assign(cfg,JSON.parse(JSON.stringify(was)));
  let rows=cfg.status;
  const held=JSON.stringify(cfg0.status)+"|"+[cfg0.status_enabled===true,cfg0.idle_r,cfg0.idle_g,cfg0.idle_b,cfg0.idle_mode,cfg0.brightness].join();
  let savedKey=held,errs={},topErr="",tryUntil=0,tryShown=null,tryTimer=null,tryRow=-1;
  /* Try it's label is worked out from the state on every tick (2026-12-15): a
     one-shot timer that reset it could be lost, and the button stayed on
     "Showing..." on a real unit. */
  const paintTry=()=>{const left=Math.ceil((tryUntil-Date.now())/1000);
    document.querySelectorAll("[data-try]").forEach(b=>{const on=+b.dataset.try===tryRow&&left>0;
      const t=on?"Showing for "+left+" s...":"Try it";if(b.textContent!==t)b.textContent=t;});};
  const adv=new Set();           /* rows whose condition is edited as JSON */
  const bad=new Set();           /* rows whose JSON does not parse (not staged) */
  const label=id=>(sts.find(s=>s.id===id)||{}).label||id;
  const summary=when=>{
    const f=friendly(when);
    if(f===null)return "A custom condition (see Advanced)";
    if(!f.length)return "Always (when no row above matches)";
    return f.map(c=>label(c.id)+" is "+(c.on?"on":"off")).join(" and ");};
  const build=()=>({...cfg,status_enabled:cfg.status_enabled===true,status:rows});
  const keyOf=()=>JSON.stringify(rows)+"|"+[cfg.status_enabled===true,cfg.idle_r,cfg.idle_g,cfg.idle_b,cfg.idle_mode,cfg.brightness].join();

  /* ---- 1. the live preview ---- */
  const bigSw=swatch(true),liveT=h("div",{class:"big-t"}),liveWhy=h("div",{class:"why"}),liveRgb=h("div",{class:"rgb"});
  const live=card("Right now","sun",h("div",{class:"led-live"},
    h("div",{class:"sw"},bigSw),h("div",{class:"tx"},liveT,liveWhy,liveRgb)));
  function why(){
    const s=led.status||{};
    if(led.priority==null)return "The LED is not running (switched off in the settings, or the unit is asleep).";
    if(led.priority==="critical")return "Updating firmware";
    if(led.priority==="alert"){
      if(Date.now()<tryUntil&&tryShown&&tryShown.r===led.r&&tryShown.g===led.g&&tryShown.b===led.b&&tryShown.mode===led.mode)return "Previewing a colour from this page";
      return "Alert set by a rule or script (over the status)"+(s.row>=0?"; the status row would be "+(s.row+1)+" - "+s.name:"");}
    if(led.priority==="status"&&s.row>=0)return "Status row "+(s.row+1)+" - "+s.name;
    if(led.priority==="notice")return "Bluetooth pairing window open";
    if(led.priority==="status")return "Status, set by the firmware";
    if(s.enabled===false)return "Status table off: idle colour shown (turn the table on in Status rows)";
    return "Idle colour (no status row matches)";}
  function paintLive(){
    if(led.priority==null){bigSw.set(120,120,120,"off");liveT.textContent="LED off";liveRgb.textContent="";}
    else{bigSw.set(led.r,led.g,led.b,led.mode);
      liveT.textContent=(MODE_TXT[led.mode]||led.mode)+" "+({idle:"idle",status:"status",notice:"notice",alert:"alert",critical:"firmware update"}[led.priority]||"");
      liveRgb.textContent="rgb("+led.r+", "+led.g+", "+led.b+")";}
    liveWhy.textContent=why();}

  /* ---- 2. the rows ---- */
  const list=h("div",{}),topBanner=h("div",{});
  const dirtyChip=h("span",{class:"chip warn",style:"display:none"},h("i",{class:"d"}),"Unsaved edits");
  const dirtyNow=()=>keyOf()!==held;
  function stage(){
    for(const e of Object.keys(errs))if(!rows[e])delete errs[e];
    const k=keyOf();
    dirtyChip.style.display=(k!==savedKey)?"":"none";
    if(k===held&&store.pending.has("led_manager"))store.unstage("led_manager");
    else if(k!==held&&!clientErrors())store.stage("led_manager",build());
    paintHighlight();paintLive();}
  function clientErrors(){
    for(let i=0;i<rows.length;i++){
      const n=rows[i].name;
      if(!n||n.length>24)return "Row "+(i+1)+": the name must be 1 to 24 characters.";
      if(bad.has(i))return "Row "+(i+1)+": the condition is not valid JSON.";}
    return "";}
  function paintHighlight(){
    const on=(!dirtyNow()&&led.status&&led.status.enabled!==false)?led.status.row:-1;
    [...list.children].forEach((c,i)=>{
      c.classList.toggle("on",i===on);
      const t=c.querySelector(".led-now");if(t)t.style.display=(i===on)?"":"none";});}
  function apiErr(i){
    const r=(led.status&&led.status.error_rows||[]).find(e=>e.row===i);
    return r?"This row's condition could not be read, so it is skipped: "+r.error:"";}

  function condBox(i){
    const r=rows[i],box=h("div",{class:"led-cond"});
    const paint=()=>{
      box.replaceChildren();
      const g=friendly(r.when);
      if(adv.has(i)||g===null){
        const ta=h("textarea",{spellcheck:"false",oninput:e=>{
          try{const v=JSON.parse(e.target.value);if(!Array.isArray(v))throw new Error("must be an array of conditions");
            r.when=v;bad.delete(i);msg.textContent="";}
          catch(x){bad.add(i);msg.textContent="Not valid: "+x.message;}
          sumEl.textContent=summary(r.when);delete errs[i];stage();}},JSON.stringify(r.when,null,1));
        const msg=h("div",{class:"led-err"});
        box.append(h("div",{class:"help"},"The same conditions a rule's \"when\" holds, for example ",h("code",{},JSON.stringify(cond("wifi",true))),". An empty list is always."),ta,msg,
          g===null?null:h("button",{class:"btn sm",type:"button",onclick:()=>{adv.delete(i);bad.delete(i);paint();}},"Back to the simple editor"));
        return;}
      g.forEach((c,k)=>{
        const known=sts.some(s=>s.id===c.id);
        const sel=h("select",{onchange:e=>{c.id=e.target.value;sync();}},
          ...sts.map(s=>h("option",{value:s.id,selected:s.id===c.id},s.label)),
          known?null:h("option",{value:c.id,selected:true},c.id+" (not on this unit)"));
        const st=h("select",{onchange:e=>{c.on=e.target.value==="on";sync();}},
          h("option",{value:"on",selected:c.on},"is on"),h("option",{value:"off",selected:!c.on},"is off"));
        box.append(h("div",{class:"led-cl"},h("span",{class:"and"},k?"AND":"WHEN"),sel,st,
          h("button",{class:"btn sm gh",type:"button",title:"Remove this condition",onclick:()=>{g.splice(k,1);sync();paint();}},ic("x"))));});
      if(!g.length)box.append(h("div",{class:"help",style:"margin-bottom:6px"},"No condition: this row always matches, so put it last."));
      const unused=sts.find(s=>!g.some(c=>c.id===s.id));
      box.append(h("div",{class:"led-cl"},
        h("button",{class:"btn sm",type:"button",disabled:!unused,onclick:()=>{g.push({id:unused.id,on:true});sync();paint();}},ic("plus"),"Add condition"),
        h("button",{class:"btn sm gh",type:"button",onclick:()=>{adv.add(i);paint();}},"Advanced")));
      function sync(){r.when=toWhen(g);sumEl.textContent=summary(r.when);delete errs[i];stage();}};
    const sumEl=h("div",{class:"led-sum"},summary(r.when));
    box.sumEl=sumEl;paint();
    return box;}

  function rowCard(i){
    const r=rows[i];
    const sw=swatch(false);sw.set(r.r,r.g,r.b,r.mode);
    const err=h("div",{class:"led-err","data-rowerr":""},errs[i]||apiErr(i));
    const cb=condBox(i);
    const tryBtn=h("button",{class:"btn sm",type:"button","data-try":String(i),onclick:async()=>{
      try{await api("/api/led/try",{method:"POST",body:{r:r.r,g:r.g,b:r.b,mode:r.mode,seconds:5}});
        tryUntil=Date.now()+5000;tryRow=i;tryShown={r:r.r,g:r.g,b:r.b,mode:r.mode};paintLive();
        paintTry();clearTimeout(tryTimer);
        tryTimer=setTimeout(()=>{paintTry();poll();},5200);poll();}
      catch(e){errs[i]=e.message;err.textContent=e.message;}}},"Try it");
    const color=h("input",{type:"color",value:hex(r.r,r.g,r.b),title:"Colour",oninput:e=>{
      [r.r,r.g,r.b]=unhex(e.target.value);sw.set(r.r,r.g,r.b,r.mode);delete errs[i];stage();}});
    const mode=h("select",{onchange:e=>{r.mode=e.target.value;sw.set(r.r,r.g,r.b,r.mode);stage();}},
      ...MODES.map(([v,t])=>h("option",{value:v,selected:v===r.mode},t)));
    const mv=d=>()=>{const j=i+d;if(j<0||j>=rows.length)return;[rows[i],rows[j]]=[rows[j],rows[i]];
      const a=adv.has(i),b=adv.has(j);adv.delete(i);adv.delete(j);if(a)adv.add(j);if(b)adv.add(i);
      errs={};bad.clear();paintRows();stage();};
    const top=h("div",{class:"led-top"},h("span",{class:"no"},String(i+1)),
      h("input",{class:"nm",value:r.name,maxlength:24,placeholder:"Name",oninput:e=>{r.name=e.target.value;delete errs[i];stage();}}),
      h("span",{class:"led-now",style:"display:none"},"Showing now"),h("span",{class:"sp"}),
      h("button",{class:"btn sm gh",type:"button",title:"Move up",disabled:i===0,onclick:mv(-1)},ic("up")),
      h("button",{class:"btn sm gh",type:"button",title:"Move down",disabled:i===rows.length-1,onclick:mv(1)},
        h("span",{style:"display:inline-block;transform:rotate(180deg);line-height:0"},ic("up"))),
      h("button",{class:"btn sm gh",type:"button",title:"Delete this row",onclick:async()=>{
        if(!await confirmModal("Delete the row \""+r.name+"\"?","Delete row"))return;
        rows.splice(i,1);adv.clear();bad.clear();errs={};paintRows();stage();}},ic("trash")));
    const el=h("div",{class:"led-row"+(errs[i]?" bad":"")},top,cb.sumEl,
      h("div",{class:"led-look"},color,sw,mode,tryBtn),cb,err);
    return el;}
  function paintRows(){
    list.replaceChildren(...rows.map((_,i)=>rowCard(i)));
    if(!rows.length)list.append(h("div",{class:"help"},"No rows: the LED shows the idle colour below."));
    addBtn.disabled=rows.length>=MAX_ROWS;
    paintHighlight();}

  const addBtn=h("button",{class:"btn",type:"button",onclick:()=>{
    if(rows.length>=MAX_ROWS)return;
    /* new rows go above a last "always" row, so they can match */
    const at=(rows.length&&friendly(rows[rows.length-1].when)&&friendly(rows[rows.length-1].when).length===0)?rows.length-1:rows.length;
    rows.splice(at,0,{name:"New row",when:[],r:0,g:120,b:255,mode:"solid"});
    errs={};adv.clear();bad.clear();paintRows();stage();}},ic("plus"),"Add row");
  const restoreBtn=h("button",{class:"btn",type:"button",onclick:async()=>{
    if(!await confirmModal("Put the four rows the WiCAN ships with back? Your rows are replaced (until you leave without saving).","Restore defaults"))return;
    rows.splice(0,rows.length,...DEFAULTS());errs={};adv.clear();bad.clear();topErr="";paintRows();paintTop();stage();}},ic("refresh"),"Restore defaults");
  const saveBtn=h("button",{class:"btn pri",type:"button",onclick:save},ic("save"),"Save");
  function paintTop(){
    topBanner.replaceChildren(topErr?banner("crit","alert",topErr):null);}
  async function save(){
    topErr=clientErrors();paintTop();
    if(topErr)return;
    const body=build();
    try{
      await api("/api/settings/led_manager",{method:"PUT",body});
      savedKey=keyOf();errs={};
      store.stage("led_manager",body);
      dirtyChip.style.display="none";
      toast("Saved. Use Submit Changes to apply it: the WiCAN restarts.","ok");}
    catch(e){
      /* the firmware names the row: "status row 2 (Name): r must be 0..255" */
      const m=/status row (\d+)/.exec(e.message);
      if(m&&rows[m[1]-1]){errs={};errs[m[1]-1]=e.message;paintRows();}
      else{topErr=e.message;paintTop();}}}

  const enSw=switchCtl(cfg.status_enabled===true,v=>{cfg.status_enabled=v;stage();},{yes:"Status table on",no:"Status table off"});

  const rowsCard=card("Status rows","list",
    h("div",{class:"led-idle"},h("label",{},"Status table",enSw)),
    h("p",{class:"help",style:"margin:6px 0 10px"},"Off by default: while it is off the LED keeps the idle colour. Turn it on and the rows below decide the colour (Wi-Fi, VPN, USB and so on)."),
    h("p",{class:"help",style:"margin:0 0 10px"},"The first row from the top whose condition holds is shown. A row with no condition always matches, so it belongs last. A rule or script that sets the LED (an alert) is shown over the status."),
    topBanner,list,
    h("div",{class:"led-bar"},addBtn,restoreBtn,h("span",{class:"sp"}),dirtyChip,saveBtn),
    h("p",{class:"help",style:"margin:8px 0 0"},"Changes apply after Submit Changes (the WiCAN restarts). Try it shows a row's colour for 5 seconds without saving."));

  /* ---- 3. the idle colour and the switch ---- */
  const idleSw=swatch(false);
  const idleCol=h("input",{type:"color",value:hex(cfg.idle_r,cfg.idle_g,cfg.idle_b),oninput:e=>{
    [cfg.idle_r,cfg.idle_g,cfg.idle_b]=unhex(e.target.value);idleSw.set(cfg.idle_r,cfg.idle_g,cfg.idle_b,cfg.idle_mode);stage();}});
  const idleMode=h("select",{onchange:e=>{cfg.idle_mode=e.target.value;idleSw.set(cfg.idle_r,cfg.idle_g,cfg.idle_b,cfg.idle_mode);stage();}},
    ...IDLE_MODES.map(([v,t])=>h("option",{value:v,selected:v===cfg.idle_mode},t)));
  idleSw.set(cfg.idle_r,cfg.idle_g,cfg.idle_b,cfg.idle_mode);
  /* the global brightness (2026-12-16): percent 1..100, a slider and a number
     box that follow each other; staged and saved with the other LED settings.
     The firmware applies it after the restart, like the rest of this page. */
  const bright0=()=>cfg.brightness==null?100:cfg.brightness;
  const setBright=v=>{const n=Math.round(+v);if(!(n>=1&&n<=100))return;
    cfg.brightness=n;brSlide.value=n;if(+brNum.value!==n)brNum.value=n;stage();};
  const brSlide=h("input",{type:"range",min:1,max:100,step:1,value:bright0(),"aria-label":"LED brightness",
    style:"flex:1;min-width:120px",oninput:e=>setBright(e.target.value)});
  const brNum=h("input",{type:"number",min:1,max:100,step:1,value:bright0(),"aria-label":"LED brightness in percent",
    style:"width:72px",onchange:e=>{const n=Math.round(+e.target.value);
      if(n>=1&&n<=100)setBright(n);else e.target.value=bright0();}});
  const idleCard=card("Idle colour","sun",h("div",{class:"led-idle"},
    h("label",{},"Idle colour",h("span",{class:"led-look",style:"margin:0"},h("span",{style:"display:contents"},idleCol),idleSw,idleMode))),
    h("div",{class:"led-idle",style:"margin-top:12px"},
      h("label",{},"Brightness",h("span",{class:"led-look",style:"margin:0;display:flex;gap:8px;align-items:center"},brSlide,brNum,h("span",{},"%")))),
    h("p",{class:"help",style:"margin:10px 0 0"},"The idle colour shows when no status row matches or the table is off. Rules, scripts and firmware updates still show over both."),
    h("p",{class:"help",style:"margin:6px 0 0"},"Brightness (1 to 100 %) dims every colour the LED shows: idle, status, alerts and the firmware update. A lit colour never goes fully dark. The colours above are the ones you chose, not the dimmed ones. It applies after Submit Changes (the WiCAN restarts)."));

  p.append(live,rowsCard,idleCard);
  paintRows();paintLive();paintTop();
  const poll=async()=>{const d=await tryGet("/api/led");if(d){led=d;paintLive();paintHighlight();
    [...list.children].forEach((c,i)=>{const e=c.querySelector("[data-rowerr]");const t=errs[i]||apiErr(i);if(e&&e.textContent!==t)e.textContent=t;});}};
  await poll();
  const t=setInterval(()=>{if(conn.state==="online")poll();},2000);
  const tt=setInterval(paintTry,500);
  return()=>{clearInterval(t);clearInterval(tt);clearTimeout(tryTimer);};
};
})();
