/* web_ui_v2: Share, the dialog that turns the vehicle profile on this page into
   the file the public profile list takes (2026-12-15, a user's request: "get a
   file ready to download for a pull request"; Ali chose the mock-up's option B,
   check then download). An on-demand chunk (/ui/share.js): Automate > Parameters >
   Vehicle Specific loads it when the Share button is pressed and calls
   PAGES.__share.open(). A classic script: it shares the page's global scope (h,
   ic, modal, infoBtn, toast). Nothing here talks to the device and nothing is
   sent anywhere: the browser reads two public files and saves one or two.

   The public list (github.com/meatpiHQ/wican-fw, branch main) is built from
   sources that look different from the device's table:
     - a PID is {pid, pid_init, bus?, bus_kbps?, parameters:{NAME:"expression"}},
       a CAN filter {frame_id:"0x284", monitor_ms, period_ms?, parameters:{...}};
     - a parameter has NO unit and no class of its own there: both come from the
       name's entry in .vehicle_profiles/params.json, for every car.
   So two things go wrong silently when a table is copied over by hand, and they
   are what the dialog settles before it saves: a name the list does not know
   (the check on GitHub refuses it), and a row whose unit is not the unit the list
   has for that name (it is published under the list's unit: mV read as V).
   Expressions go out as they are: the table and the list count the bytes alike. */
(()=>{
const PARAMS_URL="https://raw.githubusercontent.com/meatpiHQ/wican-fw/main/.vehicle_profiles/params.json";
const FOLDER_URL="https://github.com/meatpiHQ/wican-fw/tree/main/vehicle_profiles";
const EXPR_MAX=95; /* the firmware's AP_EXPR_LEN without its end */
const NAME_MAX=63; /* the device keeps this much of a vehicle's name (autopid_settings.c) */
const CSS=`/* Share this vehicle profile (2026-12-15) */
#modal-root.on~.ibubble{z-index:95}
.psh{display:flex;flex-direction:column;gap:14px;max-height:min(68vh,620px);overflow-y:auto;padding:1px 4px 1px 1px}
.psh p{margin:0}.psh .lbl{display:block;color:var(--text-2);font-weight:600;font-size:13.5px;margin-bottom:6px}
.psh .hint{color:var(--text-3);font-size:12px;line-height:1.45;margin-top:5px}.psh .hint.bad{color:var(--danger)}
.psh .opt{display:flex;gap:10px;align-items:flex-start;font-size:13.5px;line-height:1.45}
.psh .opt input[type=checkbox],.psh .opt input[type=radio]{width:16px;height:16px;margin:2px 0 0;flex:none}
.psh .opt .names{color:var(--text-3)}
.psh .it{border-top:1px solid var(--border);padding-top:14px;display:flex;flex-direction:column;gap:10px}
.psh .it .hd{display:flex;gap:10px;align-items:center;font-size:13.5px;color:var(--text-2)}
.psh .it .hd>div{flex:1;min-width:0;overflow-wrap:anywhere}
.psh .it .hd b{font-family:var(--mono);font-size:12.5px;color:var(--text);margin-right:4px}
.psh .it .hd .chip{flex:none}
.psh .sub{padding-left:26px}.psh .new{display:grid;grid-template-columns:minmax(0,1fr) 92px 150px;gap:8px}
.psh .new .w{grid-column:1/-1}.psh .rowflex{gap:8px;flex-wrap:wrap}
.psh input.bad{border-color:var(--danger)}`;
document.head.append(h("style",{},CSS));

/* ---- units ---- */
const UNIT_WORDS={"none":"","degc":"°C","deg c":"°C","c":"°C","celsius":"°C","degf":"°F","deg f":"°F","f":"°F","kph":"km/h","kmh":"km/h","kmph":"km/h","volt":"V","volts":"V","amp":"A","amps":"A","miles":"mi","h":"hours","ohms":"Ohm","percent":"%"};
const unitOf=u=>{const t=String(u==null?"":u).replace(/\uFFFD/g,"°").trim(),w=UNIT_WORDS[t.toLowerCase()];return w===undefined?t:w;};
const sameUnit=(a,b)=>unitOf(a).toLowerCase()===unitOf(b).toLowerCase();
/* unit -> [what it measures, how much of that thing's base unit one of it is] */
const SCALE={mv:["v",.001],v:["v",1],kv:["v",1000],ma:["a",.001],a:["a",1],w:["w",1],kw:["w",1000],wh:["wh",1],kwh:["wh",1000],
  mah:["ah",.001],ah:["ah",1],m:["m",1],km:["m",1000],mi:["m",1609.344],"m/s":["s",3.6],"km/h":["s",1],mph:["s",1.609344],
  hpa:["p",.1],mbar:["p",.1],kpa:["p",1],bar:["p",100],psi:["p",6.894757],mpa:["p",1000],s:["t",1],min:["t",60],hours:["t",3600],ml:["l",.001],l:["l",1],ohm:["o",1],kohm:["o",1000]};
const num=x=>String(Number(x.toPrecision(7)));
const wrap=e=>/^[BS]\d+$|^\[[^[\]]+\]$/i.test(e)?e:"("+e+")";
/* the expression of the same value in another unit, or null when this page does not know how */
function convert(expr,from,to){
  const e=String(expr||"").trim(),f=unitOf(from).toLowerCase(),t=unitOf(to).toLowerCase();
  let r=null;
  if(f==="°f"&&t==="°c")r="("+wrap(e)+"-32)/1.8";
  else if(f==="°c"&&t==="°f")r=wrap(e)+"*1.8+32";
  else if(SCALE[f]&&SCALE[t]&&SCALE[f][0]===SCALE[t][0]){
    const k=SCALE[f][1]/SCALE[t][1],inv=1/k;
    r=k<1&&Math.abs(inv-Math.round(inv))<1e-6?wrap(e)+"/"+Math.round(inv):wrap(e)+"*"+num(k);}
  return e&&r&&r.length<=EXPR_MAX?r:null;
}
const alike=(a,b)=>{const x=SCALE[unitOf(a).toLowerCase()],y=SCALE[unitOf(b).toLowerCase()];return sameUnit(a,b)||!!(x&&y&&x[0]===y[0]);};

/* ---- names ---- */
const NAME_OK=/^[A-Za-z][A-Za-z0-9_]*$/;
const tidyName=s=>String(s||"").replace(/([a-z0-9])([A-Z])/g,"$1_$2").replace(/[^A-Za-z0-9]+/g,"_").replace(/^_+|_+$/g,"").toUpperCase();
const wordsOf=s=>String(s||"").replace(/([a-z])([A-Z])/g,"$1 $2").toLowerCase().split(/[^a-z]+/).filter(w=>w.length>2);
/* the list's name that looks most like this one: words in common (the first four
   letters count: charge, charged, charging), the unit as the tie-break */
function suggest(name,unit,params){
  const mine=wordsOf(name);let best="",top=0;
  for(const[k,v]of Object.entries(params)){
    const theirs=[...wordsOf(k),...wordsOf(v.description)];
    const hits=mine.filter(w=>theirs.some(t=>t.slice(0,4)===w.slice(0,4))).length;
    if(!hits)continue;
    const u=(v.settings||{}).unit,score=hits+(unitOf(unit)&&sameUnit(unit,u)?.8:unitOf(unit)&&alike(unit,u)?.6:0);
    if(score>top){top=score;best=k;}}
  return best;
}
/* the list's numbered names (HV_C_V_001 to 192, HV_T_1 to 35): {prefix, width, nums, description, unit} */
function seriesOf(params){
  const m=new Map();
  for(const[k,v]of Object.entries(params)){
    const x=/^(.*?)(\d+)$/.exec(k);if(!x)continue;
    if(!m.has(x[1]))m.set(x[1],{prefix:x[1],width:x[2].length,nums:new Map(),description:String(v.description||"").replace(/\s*#?\d+\s*$/,""),unit:(v.settings||{}).unit});
    m.get(x[1]).nums.set(Number(x[2]),k);}
  return[...m.values()].filter(s=>s.nums.size>=5);
}

/* ---- the files ---- */
const chain=(...parts)=>parts.map(p=>String(p||"").trim().replace(/;+$/,"")).filter(Boolean).map(p=>p+";").join("");
const hexId=id=>"0x"+Number(id).toString(16).toUpperCase().padStart(Number(id)>0x7FF?8:3,"0");
const fileName=car=>(String(car||"").normalize("NFKD").replace(/[\u0300-\u036f]/g,"").toLowerCase().replace(/[^a-z0-9]+/g,"-").replace(/^-+|-+$/g,"")||"vehicle-profile")+".json";
const isOn=x=>x&&x.enabled!==false;
const isPgn=pd=>/^\s*PGN:/i.test(String((pd&&pd.cmd)||""));
const plural=(n,one,many)=>n+" "+(n===1?one:many||one+"s");
const listed=(a,max)=>a.slice(0,max).join(", ")+(a.length>max?" and "+(a.length-max)+" more":"");

/* src: {name, init, customInit, pids, customPids, filters, customFilters, cars()}
   cars() resolves to the published list's cars, or null when it cannot be read */
function open(src){
  const st={name:String(src.name||""),custom:false,names:{},units:{},desc:{}};
  let params=null,cars=null,state="loading";
  const on={pids:(src.pids||[]).filter(isOn),customPids:(src.customPids||[]).filter(isOn),filters:(src.filters||[]).filter(isOn),customFilters:(src.customFilters||[]).filter(isOn)};
  const anyCustom=on.customPids.length+on.customFilters.length>0;
  if(!on.pids.length&&!on.filters.length&&anyCustom)st.custom=true; /* everything was written on the Custom tab */

  /* ---- the rows that go into the file, and what stays behind ---- */
  const muxed=f=>(f.parameters||[]).some(p=>p.mux_expr);
  function rows(){
    const left=[];
    const offIn=(...k)=>k.reduce((a,x)=>a+(src[x]||[]).length-on[x].length,0);
    const off=offIn("pids","filters")+(st.custom?offIn("customPids","customFilters"):0);
    if(off)left.push(plural(off,"row")+" switched off");
    const pds=[...on.pids.map(p=>[p,false]),...(st.custom?on.customPids.map(p=>[p,true]):[])];
    const pgn=pds.filter(([p])=>isPgn(p)).length;if(pgn)left.push(plural(pgn,"J1939 group"));
    const fls=[...on.filters,...(st.custom?on.customFilters:[])];
    const offPrm=[...pds.map(([p])=>p),...fls].reduce((a,x)=>a+(x.parameters||[]).filter(p=>!isOn(p)).length,0);
    if(offPrm)left.push(plural(offPrm,"parameter")+" switched off");
    const noId=fls.filter(f=>!Number(f.frame_id)).length;if(noId)left.push(plural(noId,"CAN filter")+" without a CAN ID");
    const bus=fls.filter(f=>Number(f.frame_id)&&f.bus&&f.bus!=="obd").length;if(bus)left.push(plural(bus,"CAN filter")+" on another bus (the list cannot hold its bus)");
    const mux=fls.filter(f=>Number(f.frame_id)&&!(f.bus&&f.bus!=="obd")&&muxed(f)).length;if(mux)left.push(plural(mux,"CAN filter")+" with a multiplexed signal");
    return{left,
      pids:pds.filter(([p])=>!isPgn(p)).map(([p,custom])=>({src:p,custom,where:String(p.cmd||"").trim(),prm:(p.parameters||[]).filter(isOn)})).filter(r=>r.prm.length),
      filters:fls.filter(f=>Number(f.frame_id)&&!(f.bus&&f.bus!=="obd")&&!muxed(f)).map(f=>({src:f,where:hexId(f.frame_id),prm:(f.parameters||[]).filter(isOn)})).filter(r=>r.prm.length)};
  }
  /* ---- what has to be settled ---- */
  /* the names the list does not know: three or more that differ in their number
     alone (Cell1, Cell2, ...) are one item, settled once */
  function unknownItems(all){
    if(!params)return[];
    const items=[],by=new Map(),seen=new Set();
    for(const p of all){const n=p.name;if(!n||params[n]||seen.has(n))continue;seen.add(n);
      const x=/^(.*?)(\d+)(\D*)$/.exec(n),k=x?x[1]+"#"+x[3]:n;
      if(!by.has(k))by.set(k,[]);by.get(k).push({p,x});}
    for(const[k,v]of by){
      if(v.length>=3&&v[0].x)items.push({key:k,group:v.map(e=>({p:e.p,digits:e.x[2],n:Number(e.x[2])})),pre:v[0].x[1],post:v[0].x[3],first:v[0].p});
      else for(const e of v)items.push({key:e.p.name,first:e.p});}
    return items;
  }
  const series=()=>{if(!series.s)series.s=seriesOf(params);return series.s;};
  const fits=(it,s)=>{const shift=it.group.some(g=>g.n===0)?1:0;return it.group.every(g=>s.nums.has(g.n+shift))?shift:-1;};
  const pick=it=>{ /* this item's answers, with the suggestion filled in and nothing chosen */
    let a=st.names[it.key];
    if(!a){
      a=st.names[it.key]={choice:"",to:"",series:"",name:it.group?tidyName(it.pre):tidyName(it.key),desc:"",unit:unitOf(it.first.unit),cls:String(it.first.class||"")||"none"};
      if(it.group){const can=series().filter(s=>fits(it,s)>=0);const s=can.find(x=>alike(it.first.unit,x.unit))||(unitOf(it.first.unit)?null:can[0]);a.series=s?s.prefix:"";}
      else a.to=suggest(it.key,it.first.unit,params);}
    return a;};
  const newName=(it,a,g)=>it.group?tidyName(a.name)+(/\d$/.test(tidyName(a.name))||it.pre.endsWith("_")?"_":"")+g.digits+(it.post?"_"+tidyName(it.post):""):a.name;
  /* parameter -> its name in the file ("" while it is open), and the names to add to params.json */
  function resolve(items){
    const to=new Map(),add={};
    for(const it of items){
      const a=pick(it),all=it.group||[{p:it.first}];
      const s=it.group&&series().find(x=>x.prefix===a.series),shift=s?fits(it,s):-1;
      for(const g of all){
        let n="";
        if(a.choice==="known")n=it.group?(shift>=0?s.nums.get(g.n+shift):""):(params[a.to]?a.to:"");
        else if(a.choice==="new"&&a.desc.trim().length>2){
          n=newName(it,a,g);
          if(!NAME_OK.test(n)||params[n])n="";
          else{const lim=k=>g.p[k]==null||g.p[k]===""?{}:{[k]:String(g.p[k])};
            add[n]={description:a.desc.trim()+(it.group?" "+g.digits:""),settings:{unit:a.unit,class:a.cls||"none",...lim("min"),...lim("max")}};}}
        to.set(g.p.name,n);}}
    return{to,add};
  }
  /* a few published profiles have a name in two PIDs. The page's import calls the second
     one X_2 (profileToPids): it goes out as X again, where the list does have an X twice */
  let often=null;
  const twin=n=>{
    const x=/^(.+)_([2-9])$/.exec(n||"");if(!x||params[n]||!params[x[1]])return"";
    if(!often){often=new Map();for(const c of cars||[]){const k=new Map();
      for(const q of[...(c.pids||[]),...(c.filters||[])])for(const p of(q.parameters||[]))k.set(p.name,(k.get(p.name)||0)+1);
      for(const[a,b]of k)if(b>(often.get(a)||1))often.set(a,b);}}
    return(often.get(x[1])||1)>=Number(x[2])?x[1]:"";};
  function look(){
    const r=rows(),all=[...r.pids,...r.filters].flatMap(x=>x.prm),back=new Map();
    if(params)for(const x of[...r.pids,...r.filters]){const has=new Set(x.prm.map(p=>p.name));
      for(const p of x.prm){const b=twin(p.name);if(b&&!has.has(b)){back.set(p.name,b);has.add(b);}}}
    const items=unknownItems(all.filter(p=>!back.has(p.name))),{to,add}=resolve(items);
    const final=p=>back.get(p.name)||(to.has(p.name)?to.get(p.name):p.name);
    const stop=[]; /* what only the page behind the dialog can settle */
    const blank=all.filter(p=>!String(p.name||"").trim()||!String(p.expression||"").trim()).length;
    if(blank)stop.push(plural(blank,"parameter has","parameters have")+" no name or no expression. Fill it in on the page, then share again.");
    if(!r.pids.length)stop.push("The public list takes a profile with one PID at least.");
    const noCmd=r.pids.filter(x=>!x.where).length;
    if(noCmd)stop.push(plural(noCmd,"PID has","PIDs have")+" no request. Fill it in on the page, then share again.");
    const seen=new Set(),twice=new Set();
    for(const p of all){const n=final(p);if(!n||back.has(p.name))continue;if(seen.has(n))twice.add(n);seen.add(n);}
    /* units: the rows grouped by "mine -> the list's" */
    const units=new Map(),bare=[];
    if(params)for(const x of[...r.pids,...r.filters])for(const p of x.prm){
      const n=final(p),e=params[n];if(!n||!e)continue;
      const theirs=unitOf((e.settings||{}).unit),mine=unitOf(p.unit);
      if(!theirs||sameUnit(mine,theirs))continue;
      if(!mine){bare.push(n+" "+theirs);continue;}
      const k=mine+">"+theirs;if(!units.has(k))units.set(k,{key:k,mine,theirs,list:[],can:true});
      const u=units.get(k);u.list.push({p,n});if(convert(p.expression,mine,theirs)==null)u.can=false;}
    /* a row that came in later (the custom box) may be one this page cannot convert */
    for(const u of units.values())if(!u.can&&st.units[u.key]==="convert")delete st.units[u.key];
    const car=String(st.name).trim(),pub=(cars||[]).find(c=>String(c.car_model||"").trim().toLowerCase()===car.toLowerCase())||null;
    const nameOk=!!pub||/^[^:]*\S\s*:\s*\S/.test(car);
    const openNames=items.filter(it=>(it.group||[{p:it.first}]).some(g=>{const n=to.get(g.p.name);return!n||twice.has(n);}));
    const openUnits=[...units.values()].filter(u=>!st.units[u.key]);
    const twiceLeft=[...twice].filter(n=>![...to.values()].includes(n));
    if(twiceLeft.length)stop.push(listed(twiceLeft,3)+(twiceLeft.length===1?" is":" are")+" in the table twice. Rename one on the page, then share again.");
    return{r,all,items,to,add,final,back,stop,units:[...units.values()],bare,twice,car,pub,nameOk,openNames,openUnits,
      n:(nameOk?0:1)+openNames.length+openUnits.length+stop.length};
  }
  /* a parameter's expression as it goes out: converted where that was chosen */
  function expr(p,n){
    const e=params&&params[n],theirs=e?unitOf((e.settings||{}).unit):"",mine=unitOf(p.unit);
    return mine&&theirs&&!sameUnit(mine,theirs)&&st.units[mine+">"+theirs]==="convert"?convert(p.expression,mine,theirs):String(p.expression||"").trim();}
  /* the profile in the public list's own form */
  function build(v){
    const prm=list=>{const o={};for(const p of list){const n=v.final(p);o[n]=expr(p,n);}return o;};
    const otherBus=p=>p.bus&&p.bus!=="obd";
    const out={car_model:v.pub?v.pub.car_model:v.car,init:chain(src.init),pids:v.r.pids.map(x=>{
      const p=x.src;
      /* a custom PID loses its tab: the tab's init goes out ahead of it (never on
         another bus, as on the device), its reply header as the ATCRA it stands for */
      const init=chain(x.custom&&!otherBus(p)?src.customInit:"",p.init,x.custom&&p.rxheader?"ATCRA"+String(p.rxheader).trim():"");
      return{pid:x.where,...(init?{pid_init:init}:{}),...(otherBus(p)?{bus:p.bus,...(Number(p.bus_kbps)?{bus_kbps:Number(p.bus_kbps)}:{})}:{}),parameters:prm(x.prm)};})};
    if(v.r.filters.length)out.filters=v.r.filters.map(x=>({frame_id:x.where,monitor_ms:Math.min(60000,Math.max(50,Math.round(Number(x.src.monitor_ms)||1000))),
      ...(Number(x.src.period_ms)>0?{period_ms:Math.round(Number(x.src.period_ms))}:{}),parameters:prm(x.prm)}));
    const files=[{name:fileName(out.car_model),text:JSON.stringify(out,null,2)+"\n"}];
    if(Object.keys(v.add).length){
      const whole={...params,...v.add},sorted={};
      for(const k of Object.keys(whole).sort())sorted[k]=whole[k];
      files.push({name:"params.json",text:JSON.stringify(sorted,null,2)+"\n"});}
    return files;
  }
  /* against the published profile of the same name: parameters added, changed, left out */
  function against(v){
    const key=(n,where,e)=>n+"|"+where+"|"+String(e).trim();
    const was=[...(v.pub.pids||[]),...(v.pub.filters||[])].flatMap(x=>(x.parameters||[]).map(p=>({n:p.name,k:key(p.name,x.pid||hexId(Number(x.frame_id)),p.expression)})));
    const take=f=>{const i=was.findIndex(f);return i>=0&&was.splice(i,1).length>0;};
    const rest=[...v.r.pids,...v.r.filters].flatMap(x=>x.prm.map(p=>{const n=v.final(p);return{n,k:key(n,x.where,expr(p,n))};})).filter(m=>!take(w=>w.k===m.k));
    const changed=rest.filter(m=>m.n&&take(w=>w.n===m.n)).length,added=rest.length-changed,gone=was.length;
    return!added&&!changed&&!gone?"In the list already, and yours is the same.":"In the list already. Yours adds "+plural(added,"parameter")+", changes "+changed+" and leaves out "+gone+".";
  }

  /* ---- the dialog ---- */
  const nameHint=h("div",{class:"hint"}),sum=h("span",{}),sumRow=h("label",{class:"opt"},h("input",{type:"checkbox",checked:true,disabled:true}),sum),extra=h("div",{class:"hint"}),listNote=h("div",{style:"display:contents"}),nameBox=h("div",{style:"display:contents"}),unitBox=h("div",{style:"display:contents"}),stopBox=h("div",{style:"display:contents"}),saved=h("div",{style:"display:none"});
  const left=h("span",{class:"help",style:"margin-right:auto;align-self:center"});
  const nameIn=h("input",{id:"psh-car",value:st.name,placeholder:"Make: Model, years",oninput:e=>{st.name=e.target.value;touch();paint();}});
  const radio=(key,val,a,label,fn)=>h("label",{class:"opt"},h("input",{type:"radio",name:"psh-"+key,checked:a.choice===val,onchange:()=>{a.choice=val;touch();fn();}}),h("span",{},label));
  const touch=()=>{saved.style.display="none";saved.replaceChildren();};
  const chipOf=(ok,yes,no)=>chip(ok?yes:no,ok?"ok":"warn");
  let seq=0;
  function nameItem(it,v){
    const a=pick(it),id=String(++seq),many=it.group?it.group.length:1;
    const chipEl=h("span",{class:"chip"}),why=h("div",{class:"hint bad"}),sub=h("div",{class:"sub"});
    /* repainted on every key without building the fields again */
    const state=w=>{
      const list=(it.group||[{p:it.first}]).map(g=>w.to.get(g.p.name)),dup=list.filter(n=>n&&w.twice.has(n)),ok=list.every(n=>n)&&!dup.length;
      chipEl.className="chip "+(ok?"ok":"warn");chipEl.replaceChildren(h("span",{class:"d"}),ok?"Ready":a.choice?"Not complete":"Choose one");
      const nm=it.group?it.group.map(g=>newName(it,a,g)).find(n=>params[n]||!NAME_OK.test(n))||"":a.name;
      why.textContent=dup.length?listed(dup,2)+(dup.length===1?" is":" are")+" in this profile already."
        :a.choice==="known"&&!it.group&&a.to&&!params[a.to]?a.to+" is not in the list."
        :a.choice==="new"&&nm&&params[nm]?nm+" is in the list: use it as a name of the list."
        :a.choice==="new"&&nm&&!NAME_OK.test(nm)?"Letters, digits and _ only, a letter first.":"";
      why.style.display=why.textContent?"":"none";};
    const known=()=>{
      if(it.group){
        const can=series().filter(s=>fits(it,s)>=0);
        if(!can.length)return null;
        const lab=s=>{const sh=fits(it,s),ns=it.group.map(g=>g.n+sh);return s.nums.get(Math.min(...ns))+" to "+s.nums.get(Math.max(...ns))+" ("+s.description+(unitOf(s.unit)?", "+unitOf(s.unit):"")+")";};
        return h("div",{class:"sub"},h("select",{"aria-label":"Numbered names of the list",onchange:e=>{a.series=e.target.value;touch();paint(true);}},
          h("option",{value:"",selected:!a.series},"Choose the names"),...can.map(s=>h("option",{value:s.prefix,selected:s.prefix===a.series},lab(s)))));}
      const say=h("div",{class:"hint"}),tell=()=>{const e=params[a.to];say.textContent=e?e.description+(unitOf((e.settings||{}).unit)?", "+unitOf(e.settings.unit):""):"Type a few letters to search the list's names.";};
      tell();
      return h("div",{class:"sub"},h("input",{class:"mono",list:"psh-names","aria-label":"Name of the list for "+it.key,value:a.to,placeholder:"Search the list's names",
        oninput:e=>{a.to=e.target.value.trim();tell();touch();paint();}, /* the units follow when the field is left: they are built again then */
        onchange:()=>paint(true)}),say);};
    const fresh=()=>h("div",{class:"sub new"},
      h("input",{class:"mono w","aria-label":it.group?"New name, without the number":"New name",value:a.name,oninput:e=>{a.name=e.target.value.trim();touch();paint();}}),
      h("input",{"aria-label":"What it is",placeholder:"What it is, in a few words",value:a.desc,oninput:e=>{a.desc=e.target.value;touch();paint();}}),
      h("input",{class:"mono","aria-label":"Unit",placeholder:"Unit",value:a.unit,oninput:e=>{a.unit=e.target.value.trim();touch();paint();}}),
      h("select",{"aria-label":"Class",title:"What kind of value this is, for Home Assistant",onchange:e=>{a.cls=e.target.value;touch();paint();}},
        ...classes(a.cls).map(c=>h("option",{value:c,selected:c===a.cls},c==="none"?"no class":c))));
    const el=h("div",{class:"it","data-name":it.key},
      h("div",{class:"hd"},h("div",{},h("b",{},it.group?it.pre+it.group[0].digits+it.post+" to "+it.pre+it.group[many-1].digits+it.post:it.key),
        it.group?" are "+many+" names the list does not have":" is not a name of the list"),chipEl));
    const body=()=>{const k=known();sub.remove();
      el.replaceChildren(el.firstChild,...[k&&radio(id,"known",a,"Use "+(it.group?"numbered names":"a name")+" of the list",again),k&&a.choice!=="new"?k:null,
        radio(id,"new",a,it.group?"Keep them as new names":"Keep it as a new name",again),a.choice==="new"?fresh():null,why].filter(Boolean));};
    const again=()=>{body();paint(true);};
    body();state(v);el.state=state;return el;
  }
  function classes(cur){
    const s=new Set(Object.values(params||{}).map(x=>(x.settings||{}).class).filter(Boolean));s.delete("none");if(cur&&cur!=="none")s.add(cur);
    return["none",...[...s].sort()];}
  function unitItem(u){
    const names=[...new Set(u.list.map(x=>x.n))],done=st.units[u.key];
    const set=c=>()=>{st.units[u.key]=c;touch();paint(true);};
    return h("div",{class:"it","data-unit":u.key},
      h("div",{class:"hd"},h("div",{},h("b",{},names.length>2?names[0]+" and "+(names.length-1)+" more":names.join(", ")),
        (names.length===1?" is":" are")+" in "+u.mine+" here and in "+u.theirs+" in the list"),chipOf(!!done,done==="convert"?"Converted":"Ready","Unit differs")),
      h("div",{class:"rowflex"},
        u.can?h("button",{class:"btn sm",type:"button","aria-pressed":String(done==="convert"),disabled:done==="convert",onclick:set("convert")},"Convert to "+u.theirs+" in the file"):null,
        h("button",{class:"btn sm gh",type:"button","aria-pressed":String(done==="same"),disabled:done==="same",title:"The expression gives "+u.theirs+" already, only the unit on this page is wrong",onclick:set("same")},"It is "+u.theirs+" already")),
      u.can?null:h("div",{class:"hint"},"This page cannot convert "+u.mine+" to "+u.theirs+". If the values are in "+u.mine+", change the expression on the page first."));
  }
  let shape="";
  /* full: the fields are built again (a choice was made); else the words alone */
  function paint(full){
    const v=look();paint.v=v;
    nameIn.classList.toggle("bad",!v.nameOk);
    nameHint.classList.toggle("bad",!v.nameOk);
    nameHint.textContent=!v.nameOk?"Write it as Make: Model, for example Toyota: bZ4X 2022-2025.":state==="loading"?"":v.pub?against(v):cars?"Not in the list yet: this adds it.":"";
    const ns=v.r.pids.filter(x=>!x.custom).length,np=v.r.pids.filter(x=>!x.custom).reduce((a,x)=>a+x.prm.length,0),vf=on.filters.filter(f=>v.r.filters.some(x=>x.src===f)).length;
    sum.textContent=plural(ns,"vehicle-specific PID")+", "+plural(np,"parameter")+(vf?", "+plural(vf,"CAN filter"):"");
    sumRow.style.display=ns||vf||!anyCustom?"":"none";
    extra.textContent=[v.r.left.length?"Left out: "+v.r.left.join(", ")+".":"",
      v.bare.length?(v.bare.length===1?"One parameter has":v.bare.length+" parameters have")+" no unit here. The list reads "+(v.bare.length===1?"it":"them")+" as: "+listed(v.bare,3)+".":"",
      v.back.size?"The list has a name twice here: "+listed([...v.back].map(([a,b])=>a+" goes out as "+b),3)+".":""].filter(Boolean).join(" ");
    extra.style.display=extra.textContent?"":"none";
    const key=v.items.map(i=>i.key+(i.group?i.group.length:"")).join("|");
    if(key!==shape){shape=key;nameBox.replaceChildren(...v.items.map(it=>nameItem(it,v)));}
    for(const el of nameBox.children)el.state(v);
    if(full||paint.units!==v.units.map(u=>u.key+u.list.length).join("|")){paint.units=v.units.map(u=>u.key+u.list.length).join("|");unitBox.replaceChildren(...v.units.map(unitItem));}
    stopBox.replaceChildren(...v.stop.map(t=>h("div",{class:"it"},h("div",{class:"hint bad",style:"margin:0"},t))));
    left.textContent=state==="loading"?"Reading the public list…":v.n?plural(v.n,"thing")+" to settle":params?"Ready":"Not checked";
    dl.disabled=state==="loading"||v.n>0;
  }
  const links=[];
  const give=f=>{const url=URL.createObjectURL(new Blob([f.text],{type:"application/json"}));links.push(url);return h("a",{href:url,download:f.name,class:"mono"},f.name);};
  function save(){
    const v=look();if(v.n||state==="loading")return;
    const files=build(v).map(give);
    /* a browser may ask, or drop, a second file of one click: the names stay as links */
    files.forEach((a,i)=>setTimeout(()=>a.click(),i*400));
    const what=(v.pub?"Open the folder of the make, then this car's file, and replace its content with the saved one.":"Open the folder of the make and add the saved file to it.")+
      (files[1]?" params.json replaces the file of that name in the .vehicle_profiles folder, in the same pull request.":"")+" GitHub makes a copy of the repository for you when you change the first file, and offers the pull request when you save. A check then runs by itself and says what is wrong, if anything is.";
    saved.replaceChildren(h("div",{class:"banner info"},ic("check"),h("div",{style:"flex:1"},"Saved ",files[0],files[1]?" and ":"",files[1]||"",files[1]?" with the new "+(Object.keys(v.add).length===1?"name":"names")+" in it":"",". Next: a pull request on GitHub.",
      infoBtn("What goes where","What goes where",what)),h("a",{href:FOLDER_URL,target:"_blank",rel:"noopener",style:"white-space:nowrap"},"Open GitHub")));
    const shut=acts.querySelector("button:not(.pri)");if(shut)shut.textContent="Close";
    saved.style.display="";if(saved.scrollIntoView)saved.scrollIntoView({block:"nearest"});
  }
  const dl=h("button",{class:"btn pri",type:"button",disabled:true,onclick:save},ic("down"),"Download");
  const cusNames=[...on.customPids.map(p=>p.name||p.cmd),...on.customFilters.map(f=>f.name||hexId(f.frame_id))];
  const body=h("div",{class:"psh"},
    h("p",{},"Makes the file the public profile list takes. It holds the name and the PIDs below, and nothing else from this device."),
    h("div",{},h("label",{class:"lbl",for:"psh-car"},"Vehicle (Make: Model, years)"),nameIn,nameHint),
    h("div",{style:"display:flex;flex-direction:column;gap:8px"},
      sumRow,
      anyCustom?h("label",{class:"opt"},h("input",{type:"checkbox",class:"psh-custom",checked:st.custom,onchange:e=>{st.custom=e.target.checked;touch();paint(true);}}),
        h("span",{},[on.customPids.length?plural(on.customPids.length,"custom PID"):"",on.customFilters.length?plural(on.customFilters.length,"custom CAN filter"):""].filter(Boolean).join(" and ")+" ",h("span",{class:"names"},listed(cusNames,4)))):null,
      extra),
    listNote,nameBox,unitBox,stopBox,saved,h("datalist",{id:"psh-names"}));
  const close=modal({title:"Share this vehicle profile",body,actions:[{label:"Cancel"}]});
  const box=$("#modal-root .modal");if(box)box.classList.add("wide");
  const acts=$("#modal-root .acts");acts.prepend(left);acts.append(dl);
  $("#modal-root").onclick=null; /* a click beside the dialog would lose what was typed into it */
  async function load(){
    state="loading";listNote.replaceChildren();paint();
    const[p,c]=await Promise.all([
      (async()=>{try{const r=await fetch(PARAMS_URL);if(!r.ok)return null;const j=await r.json();return j&&typeof j==="object"&&Object.keys(j).length?j:null;}catch(_){return null;}})(),
      Promise.resolve(src.cars?src.cars():null).catch(()=>null)]);
    if(!body.isConnected)return;
    params=p;cars=c;series.s=null;often=null;state=params?"ready":"offline";
    /* a published name longer than the device keeps was cut when the profile was chosen */
    const cut=String(src.name||"").trim(),whole=cut.length>=NAME_MAX-2?(cars||[]).filter(x=>String(x.car_model||"").length>NAME_MAX&&x.car_model.startsWith(cut)):[];
    if(whole.length===1&&st.name===String(src.name||""))st.name=nameIn.value=whole[0].car_model;
    const dlist=$("#psh-names",body);
    if(params)dlist.replaceChildren(...Object.entries(params).map(([k,v])=>h("option",{value:k},v.description||"")));
    else listNote.replaceChildren(h("div",{class:"banner warn"},ic("alert"),h("div",{style:"flex:1"},"The public list cannot be read from here, so names and units are not checked. This browser needs the internet for it."),
      h("button",{class:"btn sm",type:"button",onclick:load},"Try again")));
    paint(true);
  }
  load();
  return{close};
}
PAGES.__share={open,convert,suggest,seriesOf,unitOf};
})();
