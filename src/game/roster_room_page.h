// The Roster Editor's page (roster_room.cpp serves it): one file, no outside scripts. In pieces, since some compilers cap
// a string literal's length. It was called the Roster Room until 1.1.7, and the code's own names still say so.
#pragma once
#include <string>

namespace blitz {
    inline const std::string& roster_room_page() {
        static const std::string page = std::string(R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Roster Editor</title>
<style>
@font-face{font-family:"Barlow Condensed";font-style:italic;font-weight:800;src:url(/a/BarlowCondensed-ExtraBoldItalic.ttf)}
@font-face{font-family:"Barlow Condensed";font-style:italic;font-weight:700;src:url(/a/BarlowCondensed-BoldItalic.ttf)}
@font-face{font-family:"Inter";font-weight:100 900;src:url(/a/InterVariable.ttf)}
:root{--ground:#020712;--navy:#070F22;--deep:#0D1A3A;--glass:rgba(6,18,44,.92);--rim:rgba(143,239,245,.7);--rim-soft:rgba(143,239,245,.24);
--text:#F2F2F2;--dim:#B8C4DA;--yellow:#F6D400;--yellow-hi:#FFE14A;--red:#E0483E;--cyan:#8FEFF5;
--display:"Barlow Condensed","Avenir Next Condensed",sans-serif;--body:"Inter",system-ui,-apple-system,sans-serif}
*{box-sizing:border-box}
html,body{margin:0;min-height:100%;color:var(--text);font:500 15px/1.35 var(--body)}
body{background:radial-gradient(80% 60% at 100% 0%,rgba(63,10,95,.55),transparent 70%),radial-gradient(70% 60% at 0% 100%,rgba(13,26,58,.9),transparent 70%),var(--ground)}
.cap{font-family:var(--display);font-style:italic;font-weight:800;text-transform:uppercase;letter-spacing:.02em}
header{position:sticky;top:0;z-index:5;display:flex;align-items:center;gap:18px;padding:12px 24px 14px;
 background:linear-gradient(180deg,rgba(2,7,18,.97),rgba(2,7,18,.85));backdrop-filter:blur(6px)}
header::after{content:"";position:absolute;left:0;right:0;bottom:0;height:4px;background:url(/a/ui/rule_flame.png) center/100% 100% no-repeat}
header img{height:44px}
h1{white-space:nowrap;margin:0;font:italic 800 40px/1 var(--display);color:var(--yellow);text-transform:uppercase;letter-spacing:.02em;text-shadow:0 2px 0 #000}
.sub{color:var(--dim);font-size:15px;max-width:80ch}
.grow{flex:1}
button{white-space:nowrap;font:italic 800 18px/1 var(--display);text-transform:uppercase;letter-spacing:.04em;cursor:pointer;border-radius:3px;
 border:2px solid var(--rim-soft);background:var(--deep);color:var(--text);padding:10px 16px}
button:hover,button:focus-visible{border-color:var(--yellow);outline:none;color:var(--yellow-hi)}
#lock{background:linear-gradient(180deg,var(--yellow-hi),var(--yellow));color:#101018;border-color:#fff3a0;font-size:26px;padding:12px 30px;}
#lock:hover{color:#000;filter:brightness(1.08)}
main{display:grid;grid-template-columns:240px 1fr;gap:20px;padding:20px 24px 40px}
.frame{position:relative;background:linear-gradient(rgba(6,18,44,.82),rgba(6,18,44,.82)),url(/a/ui/grid_tile.png);background-color:var(--glass);border:2px solid var(--rim-soft);border-radius:4px}
.frame::before,.frame::after{content:"";position:absolute;width:22px;height:22px;background-size:contain;background-repeat:no-repeat;pointer-events:none}
.frame::before{left:-6px;top:-6px;background-image:url(/a/ui/chrome_corner_tl.png)}
.frame::after{right:-6px;bottom:-6px;background-image:url(/a/ui/chrome_corner_br.png)}
#left{display:flex;flex-direction:column;gap:14px;min-width:0}
#pack{white-space:normal;font-size:23px;line-height:1.05;padding:14px 12px}
nav{display:grid;grid-template-columns:minmax(0,1fr);gap:4px;align-content:start;max-height:calc(100vh - 200px);overflow:auto;padding:10px}
nav button{text-align:left;display:flex;justify-content:space-between;font-size:17px;border-color:transparent;background:transparent;padding:8px 10px}
nav button.on{border-color:var(--yellow);background:rgba(246,212,0,.08);color:var(--yellow)}
nav .dot{color:var(--yellow);font-style:normal}
section{padding:18px 22px 24px}
section h2{margin:0 0 4px;font:italic 800 38px/1 var(--display);color:var(--yellow);text-transform:uppercase}
.groups{display:flex;flex-wrap:wrap;gap:6px 28px}.g{flex:0 0 auto}
.group{margin:18px 0 8px;color:var(--dim);font:600 14px/1 var(--body)}
.slots{display:flex;flex-wrap:wrap;gap:10px}
.bench{flex:0 0 100%;margin-top:14px;border-top:1px solid var(--rim-soft);padding-top:14px}
.bench summary{margin:0;color:var(--text);font:600 15px/1.2 var(--body)}.bench summary span{color:var(--dim);font-weight:500}
.bench .slots{margin-top:12px}
.slot{width:150px;background:var(--navy);border:2px solid var(--rim-soft);border-radius:4px;padding:7px;text-align:center;cursor:pointer;transition:border-color .1s}
.slot:hover{border-color:var(--rim)}
.slot.set{border-color:var(--yellow);box-shadow:inset 0 0 0 1px rgba(246,212,0,.3)}
.slot img,.pick img{width:100px;height:73px;object-fit:cover;background:#18284e;border-radius:3px;display:block;margin:0 auto 5px}
.slot .pos{font:600 13px/1 var(--body);color:var(--dim)}
.slot .nm{font:italic 800 20px/1.1 var(--display);text-transform:uppercase;white-space:nowrap;overflow:hidden;text-overflow:ellipsis;margin-top:3px}
#picker{position:fixed;inset:0;background:rgba(2,7,18,.82);display:none;align-items:center;justify-content:center;z-index:9}
#picker .box{padding:18px 20px;max-width:960px;max-height:86vh;overflow:auto}
#ptitle{font:italic 800 28px/1 var(--display);color:var(--yellow);text-transform:uppercase}
#picker .list{display:flex;flex-wrap:wrap;gap:10px;margin-top:12px}
.pick{width:124px;padding:7px;border:2px solid var(--rim-soft);border-radius:4px;text-align:center;cursor:pointer;background:var(--navy)}
.pick:hover{border-color:var(--rim)}.pick.cur{border-color:var(--yellow)}
.pick .nm{font:italic 800 18px/1.1 var(--display);text-transform:uppercase;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.out{color:var(--red);font-weight:800}
#reset{margin-top:22px;font-size:16px}
#done{position:fixed;inset:0;background:var(--ground);display:none;align-items:center;justify-content:center;flex-direction:column;gap:14px;text-align:center;z-index:10}
#done{padding:24px}
#done img{width:460px;max-width:100%;height:auto}
#done h2{font:italic 800 clamp(44px,14vw,72px)/1 var(--display);color:var(--yellow);margin:0;text-transform:uppercase}
@media (max-width:720px){main{grid-template-columns:1fr}nav{grid-template-columns:repeat(2,minmax(0,1fr));max-height:none}header{flex-wrap:wrap}}
#mode{flex:0 0 auto;display:flex;border:2px solid var(--rim-soft);border-radius:4px;overflow:hidden}
#mode button{border:0;border-radius:0;font-size:17px;background:transparent;padding:10px 14px}
#mode button+button{border-left:2px solid var(--rim-soft)}
#mode button.on{background:rgba(246,212,0,.14);color:var(--yellow)}
.tools{display:flex;flex-wrap:wrap;gap:10px;margin:12px 0 0}
.tools button{font-size:16px}
.slot{font:inherit;color:inherit;text-transform:none;letter-spacing:0;white-space:normal}
.slot:hover,.slot:focus-visible{color:inherit}
.modal{position:fixed;inset:0;background:rgba(2,7,18,.82);display:none;align-items:flex-start;justify-content:center;z-index:9;overflow:auto;padding:4vh 14px}
.modal.show{display:flex}
.modal .box{padding:20px 22px;width:100%;max-width:760px}
.modal h3{margin:0;font:italic 800 30px/1 var(--display);color:var(--yellow);text-transform:uppercase}
.head{display:flex;gap:10px;align-items:center;margin-bottom:14px}
label.f,.f{display:block;margin:0 0 14px}
.f>span,.cap2{display:block;color:var(--text);font:600 15px/1.2 var(--body);margin-bottom:7px}
input[type=text],input[type=number],textarea,select{width:100%;background:#050d20;color:var(--text);border:2px solid var(--rim-soft);border-radius:3px;padding:10px 12px;font:500 16px/1.4 var(--body)}
textarea{min-height:110px;resize:vertical}
textarea.mono{font:400 12.5px/1.45 ui-monospace,Menlo,Consolas,monospace;min-height:150px}
input:focus,textarea:focus,select:focus{outline:none;border-color:var(--yellow)}
.bad input,.bad textarea{border-color:var(--red)}
.why{color:#ff8d84;font-size:13px;margin-top:5px}
#fnumber .why{white-space:nowrap}
.note{color:var(--dim);font-size:14px;margin:0 0 14px}
.edit{display:grid;grid-template-columns:260px 1fr;gap:22px}
#crop{width:260px;height:190px;display:block;border:2px solid var(--rim-soft);border-radius:4px;background:#18284e;touch-action:none}
#crop.live{cursor:grab}
#crop.over{border-color:var(--yellow)}
.pbtn{display:flex;flex-wrap:wrap;gap:8px;margin-top:8px}
.pbtn button{font-size:14px;padding:8px 10px}
.tones{display:grid;grid-template-columns:repeat(6,1fr);gap:8px}
.tones button{height:46px;padding:0;border:3px solid transparent;position:relative}
.tones button.on{border-color:var(--yellow);box-shadow:0 0 0 2px #000 inset}
.tonename{font-size:14px;color:var(--dim);margin-top:6px}
.go{background:linear-gradient(180deg,var(--yellow-hi),var(--yellow));color:#101018;border-color:#fff3a0}
.go:hover,.go:focus-visible{color:#000}
button:disabled{opacity:.4;cursor:default}
.row{display:flex;flex-wrap:wrap;gap:10px;align-items:center}
.found{display:grid;gap:4px;max-height:176px;overflow:auto;margin-top:6px}
.found button{font:500 14px/1.2 var(--body);text-transform:none;letter-spacing:0;text-align:left;padding:8px 10px}
.step{border-top:1px solid var(--rim-soft);padding-top:16px;margin-top:18px}
.head+.step{border:0;padding-top:0;margin-top:0}
.diff{max-height:280px;overflow:auto;margin:10px 0;border:1px solid var(--rim-soft);border-radius:3px}
.diff div{display:grid;grid-template-columns:130px 1fr;gap:10px;padding:7px 10px;font-size:14px}
.diff div+div{border-top:1px solid rgba(143,239,245,.12)}
.diff b{color:var(--text);font-weight:600}
.diff s{color:var(--dim)}
.diff.err b{color:#ff8d84}
code{font:400 13px ui-monospace,Menlo,Consolas,monospace;color:var(--yellow-hi);user-select:all;overflow-wrap:anywhere}
.check{display:flex;gap:9px;align-items:center;font-size:14px;margin:10px 0}
.check input{width:18px;height:18px;accent-color:var(--yellow)}
.kinds{display:grid;grid-template-columns:repeat(4,1fr);gap:8px;margin-bottom:16px}
.kinds.three{grid-template-columns:repeat(3,1fr)}
.kinds.pair{grid-template-columns:1fr 1fr;margin:6px 0 8px}#how{margin-bottom:16px}
.kinds button{padding:12px 6px}
.kinds button.on{border-color:var(--yellow);color:var(--yellow);background:rgba(246,212,0,.1)}
.asks{display:flex;gap:12px}.asks .f{flex:1}#yearrow{flex:0 0 110px}
#wish{min-height:92px}
.tree{margin:0 0 14px;padding:12px 14px;background:#050d20;border:2px solid var(--rim-soft);border-radius:3px;font:400 14px/1.6 ui-monospace,Menlo,Consolas,monospace;overflow-x:auto}
.codes{columns:3;font-size:14px;color:var(--dim);margin:8px 0 14px}.codes b{color:var(--text)}
summary{cursor:pointer;font-size:14px;margin-bottom:14px}
.thumbs{display:grid;grid-template-columns:repeat(auto-fill,minmax(104px,1fr));gap:10px;max-height:300px;overflow:auto;margin:10px 0}
.thumbs div{font-size:13px;line-height:1.3;color:var(--dim);overflow-wrap:anywhere}.thumbs img{display:block;width:100%;aspect-ratio:192/140;border-radius:3px;margin-bottom:4px}
.two{display:grid;grid-template-columns:1fr 1fr;gap:18px}.two .note{margin:8px 0 0}
#toast{position:fixed;left:50%;bottom:26px;transform:translateX(-50%);background:var(--yellow);color:#101018;font:italic 800 18px/1 var(--display);text-transform:uppercase;padding:12px 20px;border-radius:3px;opacity:0;transition:opacity .2s;pointer-events:none;z-index:20}
#toast.show{opacity:1}
@media (max-width:1400px){header>img{display:none}}
@media (max-width:980px){header{flex-wrap:wrap}}
@media (max-width:720px){.kinds,.kinds.three{grid-template-columns:1fr 1fr}.two{grid-template-columns:1fr;gap:14px}.two button{width:100%}#wish{min-height:168px}.modal h3{font-size:26px}.edit{grid-template-columns:1fr}#mode{order:9;width:100%}#mode button{flex:1;padding:12px 4px;font-size:15px}main{padding:14px 12px 40px}section{padding:14px}#pack{font-size:26px;padding:18px 12px}.slot{width:calc(50% - 5px)}.g{flex:1 1 100%}#lock{padding:10px 18px;font-size:22px}h1{font-size:28px}nav{max-height:32vh}nav button{font-size:15px;padding:8px 6px}#cancel{font-size:14px;padding:10px}.diff div{grid-template-columns:100px 1fr}}
)HTML") + R"HTML(</style></head><body>
<header><img src="/a/ui/logo27_lockup.png" alt=""><h1>Roster Editor</h1><div class="grow"></div>
<div id="mode" role="group" aria-label="Lineups"><button data-m="0">Current</button><button data-m="1">All starters</button><button data-m="2">Custom</button></div>
<button id="cancel">Close without saving</button><button id="lock">Lock in</button></header>
<main><div id="left"><button id="pack" class="go">Make a whole pack with AI</button><nav id="teams" class="frame"></nav></div><section id="team" class="frame"><div class="sub">Loading…</div></section></main>

<div id="picker"><div class="box frame"><div style="display:flex;gap:10px;align-items:center"><span id="ptitle"></span><div class="grow"></div><button id="pclose">Back</button></div><div class="list" id="plist"></div></div></div>

<div id="editor" class="modal"><div class="box frame">
 <div class="head"><h3 id="etitle"></h3><div class="grow"></div><button data-close>Back</button></div>
 <div class="edit"><div><span class="cap2">Picture</span><canvas id="crop" width="384" height="280"></canvas>
  <input type="file" id="pfile" accept="image/*" hidden>
  <div class="pbtn"><button id="pchoose">Choose picture</button><button id="premove">Remove</button></div>
  <label class="f" id="zoomrow" style="margin-top:10px"><span>Zoom</span><input type="range" id="zoom" min="1" max="4" step="0.01" value="1" style="width:100%"></label>
  <p class="note" style="margin-top:8px">Drop a picture here and drag it into place. It shows in Pick Your Crew and Pro Bowl. Without one, the player gets one of the game's own faces.</p></div>
 <div><label class="f" id="fname"><span>Name on the jersey</span><input type="text" id="ename" maxlength="40" autocomplete="off" spellcheck="false"><div class="why"></div></label>
  <label class="f" id="fnumber" style="max-width:120px"><span>Number</span><input type="number" id="enumber" min="0" max="99" inputmode="numeric"><div class="why"></div></label>
  <div class="f"><span>Skin tone</span><div class="tones" id="tones"></div><div class="tonename" id="tonename"></div></div>
  <label class="f"><span>Or copy any NFL player</span><input type="text" id="find" placeholder="Search by name" autocomplete="off" spellcheck="false"></label><div class="found" id="found"></div></div></div>
 <div class="row" style="margin-top:18px"><button id="eback">Use this week's player</button><div class="grow"></div><button id="esave" class="go">Save player</button></div>
</div></div>

<div id="ai" class="modal"><div class="box frame">
 <div class="head"><h3 id="aititle"></h3><div class="grow"></div><button data-close>Back</button></div>
 <div class="step"><div class="kinds" id="kinds" role="group" aria-label="What to make"></div>
  <div class="asks"><label class="f" id="yearrow"><span>Season</span><input type="number" id="year" min="1920" max="2026" value="1999" inputmode="numeric"></label>
   <label class="f" id="teamrow"><span>Team</span><select id="aiteams"></select></label>
   <label class="f" id="gamerow"><span>Which game?</span><input type="text" id="game" placeholder="Super Bowl XXXIV, Rams against Titans" autocomplete="off" spellcheck="false"></label></div>
  <label class="f"><span>The request</span><textarea id="wish"></textarea></label>
  <div id="how"><span class="cap2">How your AI does it</span><div class="kinds pair" id="howkinds" role="group" aria-label="How your AI does it"><button data-s="1">In batches</button><button data-s="">All at once</button></div><p class="note" id="hownote"></p></div>
  <div class="two"><div><button id="aicopy" class="go">Copy for a chat</button><p class="note">For ChatGPT, Claude, Gemini and the like. Turn on web search if yours has a switch for it.</p></div>
   <div><button id="hintcopy">Copy for this computer</button><p class="note">For Claude Code, Codex and others that run here. They fill in the roster themselves while this page is open.</p></div></div></div>
 <div class="step"><label class="f" style="margin:0"><span>Bring back the answer</span><textarea id="answer" class="mono" placeholder="Paste it here. The whole answer is fine, and so are several parts one after another" spellcheck="false"></textarea></label>
  <input type="file" id="afile" accept=".json,.txt,.md,.zip,application/json,application/zip,text/plain" multiple hidden>
  <div class="row" style="margin-top:10px"><button id="aicheck">Check it</button><button id="aopen">Open a file instead</button></div></div>
 <div id="airesult"></div>
</div></div>

<div id="photos" class="modal"><div class="box frame">
 <div class="head"><h3>Add photos</h3><div class="grow"></div><button data-close>Back</button></div>
 <div class="step"><p class="note">Make a folder for each team, name each photo by its slot, and zip them together:</p>
  <pre class="tree" id="tree"></pre>
  <details><summary>Team codes and slots</summary><div class="codes" id="codes"></div><p class="note" id="slotlist"></p></details>
  <p class="note">Each photo is cropped to a head and shoulders shape, keeping the top. A photo for a slot you haven't changed goes on this week's player there. A roster file in the zip is read too, so an AI that makes files can give you everything at once.</p>
  <input type="file" id="zfile" accept=".zip,.json,image/*" multiple hidden>
  <div class="row"><button id="zopen" class="go">Choose a zip or photos</button><span class="note" style="margin:0">or drop them here</span></div>
  <div id="photoresult"></div></div>
 <div class="step"><span class="cap2">Have an AI sort them, or find them</span>
  <p class="note">It names your photos and makes the zip, or looks for photos you don't have. The request lists <span id="whose"></span>.</p>
  <div class="row"><button id="pcopy">Copy for a chat</button><button id="phint">Copy for this computer</button></div></div>
</div></div>

<div id="share" class="modal"><div class="box frame">
 <div class="head"><h3>Share rosters</h3><div class="grow"></div><button data-close>Back</button></div>
 <div class="step"><span class="cap2">Send yours</span><p class="note" id="sharenote"></p><button id="export" class="go">Save my roster as a file</button></div>
 <div class="step"><span class="cap2">Use a friend's</span><p class="note">You'll see what it changes before you use it.</p>
  <input type="file" id="rfile" accept=".json,.zip,application/json" hidden><button id="ropen">Open a roster file</button><div id="fileresult"></div></div>
</div></div>

<div id="toast" role="status"></div>
<div id="done"><img src="/a/ui/logo27_lockup.png" alt=""><h2 id="dtitle">Locked in</h2><div class="sub" id="dtext"></div></div>
<script>
)HTML" + R"HTML("use strict";
let NAMES={};
const SLOTS=[["Quarterback",[3],"QB"],["Running back",[4],"RB"],["Receivers",[5,6],"REC"],["Offensive line",[0,1,2],"OL"],["Offensive bench",[15,16,17,18,19],"bench"],
 ["Defensive line",[7,8,9],"DL"],['Back "7"',[10,11,12,13],"DEF"],["Kicker",[14],"K"],["Defensive bench",[20,21,22,23],"bench"]];
const KEYS=["OL1","OL2","OL3","QB","RB","WR1","WR2","DL1","DL2","DL3","LB1","LB2","DB1","DB2","K","QB2","RB2","WR3","WR4","OL4","DL4","LB3","DB3","DB4"],STARTERS=15;
const POS={OL:["OT","T","G","OG","C","OC","OL"],QB:["QB"],RB:["RB","FB","HB"],REC:["WR","TE","RB","FB","HB"],DL:["DE","DT","NT","DL","EDGE","OLB"],DEF:["LB","ILB","MLB","OLB","CB","S","SS","FS","DB"],K:["PK","K"],
 WR:["WR","TE"],LB:["LB","ILB","MLB","OLB"],DB:["CB","S","SS","FS","DB"]};  // the last three: the bench's
const TONES=[["lighter","#e4ba9e",5],["light","#c08a66",1],["light-medium","#93603f",2],["medium","#7e5037",3],["medium-dark","#6e412f",4],["darker","#5e3628",0]];
const toneOf=n=>(TONES.find(t=>t[2]===n)||TONES[3])[0];
const face=id=>/^\d+$/.test(id)?`https://a.espncdn.com/combiner/i?img=/i/headshots/nfl/players/full/${id}.png&w=96&h=70&format=jpg`:`/p/${encodeURIComponent(id)}`;
const benches=new Set();  // the ones open
let D=null,cur=null,crews={},touched=new Set(),mode=0,mine={},revision=0,over=false,chose=false;
const $=id=>document.getElementById(id);
function el(tag,cls,text){const e=document.createElement(tag);if(cls)e.className=cls;if(text!==undefined)e.textContent=text;return e}
const name=f=>NAMES[f]||f;
function player(f,id){return (D.players[f]||[]).find(p=>p.id===id)}
function rank(p){const m=/(\d+)$/.exec(p.depth||"");return m?+m[1]:99}
function toast(t){const e=$("toast");e.textContent=t;e.classList.add("show");clearTimeout(toast.t);toast.t=setTimeout(()=>e.classList.remove("show"),2200)}
async function post(path,body){
 try{const r=await fetch(path,{method:"POST",headers:{"Content-Type":"application/json"},body:typeof body==="string"?body:JSON.stringify(body)});return await r.json()}
 catch(e){return {ok:false,errors:[{where:"",text:"New Blitz didn't answer. Is it still open?"}],warnings:[],changes:[]}}}
const doc=teams=>({format:"blitz-custom-roster/1",keep:true,teams});  // by hand: whoever you save is yours
function took(r){if(r.custom){mine=r.custom.teams;revision=r.revision}}
const week=()=>{const m=/-w0*(\d+)$/.exec(D.week||"");return m?"the Week "+m[1]+" lineup":"this week's lineup"};
const lineup=()=>mode===1?D.full:D.live;
const customs=f=>Object.keys(mine[f]||{}).length;
// Who sits on the bench: today's backups, best first, until a team has a bench of its own (custom_roster.h bench_covers).
const benchPos=sl=>KEYS[sl].slice(0,2);
const whole=f=>KEYS.slice(0,STARTERS).every(k=>mine[f]?.[k]);
const covered=(f,pos)=>whole(f)||KEYS.some((k,i)=>i>=STARTERS&&mine[f]?.[k]&&(POS[benchPos(i)]).includes(pos));
function backup(f,sl){const starts=new Set(D.live[f]||[]),used=new Set();
 for(let i=STARTERS;i<=sl;i++){const p=(D.players[f]||[]).filter(p=>POS[benchPos(i)].includes(p.pos)&&!covered(f,p.pos)&&p.number>=0&&p.status!=="reserve"&&p.status!=="out"&&!starts.has(p.id)&&!used.has(p.id)).sort((a,b)=>rank(a)-rank(b))[0];
  if(i===sl)return p||null;if(p)used.add(p.id)}}
const weekly=(f,sl)=>sl<STARTERS?player(f,D.live[f]?.[sl]||""):backup(f,sl);

function teams(){const n=$("teams"),at=n.scrollTop;n.textContent="";for(const f of D.teams){const b=el("button",f===cur?"on":"");b.append(el("span","",name(f)));
  const c=mode===2?customs(f):crews[f]&&Object.keys(crews[f]).length;if(c)b.append(el("span","dot",mode===2?String(c):"●"));b.onclick=()=>{cur=f;render()};n.append(b)}n.scrollTop=at}
function modes(){for(const b of $("mode").children){b.classList.toggle("on",+b.dataset.m===mode);b.setAttribute("aria-pressed",+b.dataset.m===mode)}}
const slotName=sl=>KEYS[sl].replace(/(\d)$/," $1");  // as the documents name it
function card(sl,slots,grp,img,nm,set){const d=el("button","slot"+(set?" set":""));const i=el("img");i.alt="";if(img)i.src=img;d.append(i);
 d.append(el("div","pos",mode===2?slotName(sl):grp+(slots.length>1?" "+(slots.indexOf(sl)+1):"")));d.append(el("div","nm",nm));if(set)d.title="Yours";return d}
function render(){modes();teams();const s=$("team");s.textContent="";s.append(el("h2","",name(cur)));
 const custom=mode===2;
 s.append(el("div","sub","Pick a slot to change who plays there. Yellow ones are yours; the rest follow "+(!custom&&mode===1?"the full-strength lineup.":week()+".")));
 if(custom){const t=el("div","tools");const a=el("button","go","Make this team with AI");a.onclick=()=>openAi(false);const ph=el("button","","Add photos");ph.onclick=openPhotos;const b=el("button","","Share rosters");b.onclick=openShare;t.append(a,ph,b);
  if(customs(cur)){const c=el("button","","Clear "+name(cur));c.onclick=async()=>{const o={};for(const k of Object.keys(mine[cur]))o[k]=null;const r=await post("/api/custom",doc({[cur]:o}));took(r);if(!r.ok)toast(r.errors[0].text);render()};t.append(c)}
  s.append(t)}
 const c=crews[cur]||{},m=mine[cur]||{};
 const G=el("div","groups");s.append(G);for(const [label,slots,grp] of SLOTS){const bench=grp==="bench";if(bench&&!custom)continue;const row=el("div","slots");
  if(bench){const d=el("details","bench"),n=slots.filter(sl=>m[KEYS[sl]]).length,h=el("summary","",label);h.append(el("span","",n?" · "+n+" of yours":""));d.open=benches.has(label);d.ontoggle=()=>benches[d.open?"add":"delete"](label);d.append(h,row);G.append(d)}
  else{const g=el("div","g");g.append(el("div","group",label),row);G.append(g)}
  for(const sl of slots){let d;const own=custom?m[KEYS[sl]]:null;
   if(own)d=card(sl,slots,grp,picture(own,cur),`#${own.number} ${own.name.toUpperCase()}`,true);
   else{const id=(!custom&&c[sl])||lineup()[cur]?.[sl]||"";const p=bench?backup(cur,sl):id?player(cur,id):null;d=card(sl,slots,grp,p?face(p.id):"",p?`#${p.number} ${p.last.toUpperCase()}`:"—",!custom&&!!c[sl])}
   d.onclick=()=>custom?edit(sl):pick(sl,grp);row.append(d)}}
 if(!custom){const r=el("button","","Reset "+name(cur));r.id="reset";r.onclick=()=>{crews[cur]={};touched.add(cur);render()};s.append(r)}}
const picture=(p,f)=>p.image?"/c/"+p.image.slice(7):"/p/tone-"+(TONES.find(t=>t[0]===p.skin)||TONES[3])[2]+"-"+f;
for(const b of $("mode").children)b.onclick=()=>{mode=+b.dataset.m;chose=true;render()};
$("pack").onclick=()=>{if(!D)return;if(mode!==2){mode=2;render()}openAi(true)};

function pick(sl,grp){const c=crews[cur]||(crews[cur]={});$("ptitle").textContent=name(cur)+" · "+grp;const L=$("plist");L.textContent="";
 const live=el("div","pick"+(c[sl]?"":" cur"));live.append(el("img"));live.append(el("div","",mode===1?"The starter":"This week's"));live.onclick=()=>{delete c[sl];touched.add(cur);close();render()};L.append(live);
 const ps=(D.players[cur]||[]).filter(p=>POS[grp].includes(p.pos)).sort((a,b)=>rank(a)-rank(b));
 for(const p of ps){const d=el("div","pick"+(c[sl]===p.id?" cur":""));const img=el("img");img.src=face(p.id);img.alt="";d.append(img);
  d.append(el("div","nm",`#${p.number} ${p.last.toUpperCase()}`));const st=p.status==="reserve"?"IR":p.status==="out"?"OUT":(p.depth||"").toUpperCase();d.append(el("div",p.status==="reserve"||p.status==="out"?"out":"sub",st+" · "+p.pos));
  d.onclick=()=>{for(const k of Object.keys(c))if(c[k]===p.id&&+k!==sl)delete c[k];c[sl]=p.id;touched.add(cur);close();render()};L.append(d)}
 $("picker").style.display="flex"}
function close(){$("picker").style.display="none"}
$("pclose").onclick=close;

// --- One player ------------------------------------------------------------------------------------------------
let E=null;  // {sl, team, skin, img (what's on the canvas), x, y, zoom, stored, changed}
const W=192,H=140,cv=$("crop"),cx=cv.getContext("2d");
const plain=s=>s.normalize("NFD").replace(/[\u0300-\u036f]/g,"").replace(/[\u2018\u2019]/g,"'").replace(/[\u2013\u2014]/g,"-");
function edit(sl){const own=(mine[cur]||{})[KEYS[sl]],wk=weekly(cur,sl);
 E={sl,team:cur,skin:own?own.skin:wk&&wk.skin>=0?toneOf(wk.skin):"medium",img:null,x:0,y:0,zoom:1,stored:own?.image||"",changed:false};
 $("etitle").textContent=name(cur)+" · "+slotName(sl);$("ename").value=own?own.name:wk?wk.last:"";$("enumber").value=own?own.number:wk&&wk.number>=0?wk.number:"";
 $("eback").style.visibility=own?"":"hidden";$("eback").textContent=sl<STARTERS?"Use this week's player":"Take off the bench";$("find").value="";$("found").textContent="";complain({});tones();
 if(E.stored){const i=new Image(),e=E;i.onload=()=>{if(E===e&&!e.changed){e.img=i;draw()}};i.src="/c/"+E.stored.slice(7)}
 draw();show("editor");$("ename").select()}
function tones(){const t=$("tones");t.textContent="";for(const [n,c] of TONES){const b=el("button",E.skin===n?"on":"");b.style.background=c;b.title=n;b.type="button";b.setAttribute("aria-label",n);b.onclick=()=>{E.skin=n;tones();draw()};t.append(b)}$("tonename").textContent=E.skin}
function complain(o){for(const [id,k] of [["fname","name"],["fnumber","number"]]){$(id).classList.toggle("bad",!!o[k]);$(id).querySelector(".why").textContent=o[k]||""}}
function draw(){cx.fillStyle="#18284e";cx.fillRect(0,0,cv.width,cv.height);$("zoomrow").style.display=E.img&&E.changed?"":"none";$("premove").disabled=!E.img;cv.classList.toggle("live",!!E.img&&E.changed);
 if(!E.img){const f=new Image(),e=E,sk=E.skin;f.onload=()=>{if(E===e&&!e.img&&e.skin===sk)cx.drawImage(f,0,0,cv.width,cv.height)};f.src=picture({skin:sk},E.team);return}
 const i=E.img,k=Math.max(cv.width/i.width,cv.height/i.height)*E.zoom,w=i.width*k,h=i.height*k;
 E.x=Math.min(0,Math.max(cv.width-w,E.x));E.y=Math.min(0,Math.max(cv.height-h,E.y));cx.imageSmoothingQuality="high";cx.drawImage(i,E.x,E.y,w,h)}
function useFile(f){if(!f||!E)return;const u=URL.createObjectURL(f),i=new Image(),e=E;i.onload=()=>{if(E!==e)return;const k=Math.max(cv.width/i.width,cv.height/i.height);e.img=i;e.changed=true;e.zoom=1;$("zoom").value=1;e.x=(cv.width-i.width*k)/2;e.y=(cv.height-i.height*k)/4;draw()};
 i.onerror=()=>toast("That isn't a picture this browser can open");i.src=u}
$("pchoose").onclick=()=>$("pfile").click();$("pfile").onchange=e=>{useFile(e.target.files[0]);e.target.value=""};
$("premove").onclick=()=>{E.img=null;E.stored="";E.changed=false;draw()};
$("zoom").oninput=e=>{const z=+e.target.value,r=z/E.zoom;E.x=cv.width/2-(cv.width/2-E.x)*r;E.y=cv.height/2-(cv.height/2-E.y)*r;E.zoom=z;draw()};
let grab=null;cv.onpointerdown=e=>{if(!E.img||!E.changed)return;grab=[e.clientX-0,e.clientY-0,E.x,E.y];cv.setPointerCapture(e.pointerId)};
cv.onpointermove=e=>{if(!grab)return;const k=cv.width/cv.clientWidth;E.x=grab[2]+(e.clientX-grab[0])*k;E.y=grab[3]+(e.clientY-grab[1])*k;draw()};cv.onpointerup=cv.onpointercancel=()=>grab=null;
addEventListener("dragover",e=>{e.preventDefault();if(E)cv.classList.add("over")});addEventListener("dragleave",()=>cv.classList.remove("over"));
addEventListener("drop",e=>{e.preventDefault();cv.classList.remove("over");const f=[...e.dataTransfer.files];if(!f.length||!D||over)return;if(E){useFile(f[0]);return}if($("ai").classList.contains("show")){answerFiles(f);return}if(mode!==2){mode=2;render()}openPhotos();takeFiles(f,$("photoresult"))});
$("find").oninput=e=>{const q=plain(e.target.value).toLowerCase().trim(),L=$("found");L.textContent="";if(q.length<2)return;let n=0;
 for(const f of D.teams)for(const p of D.players[f]||[]){if(n>=30)return;if(p.number<0||!plain(p.first+" "+p.last).toLowerCase().includes(q))continue;n++;
  const b=el("button","",`${p.first} ${p.last} · #${p.number} ${p.pos}, ${name(f)}`);b.onclick=()=>{$("ename").value=p.last;$("enumber").value=p.number;if(p.skin>=0)E.skin=toneOf(p.skin);tones();draw();L.textContent="";$("find").value=""};L.append(b)}};
)HTML" + R"HTML(function shot(){const c=document.createElement("canvas");c.width=W;c.height=H;const x=c.getContext("2d");x.imageSmoothingQuality="high";x.drawImage(cv,0,0,W,H);return c.toDataURL("image/jpeg",.92)}
$("esave").onclick=async()=>{const k=KEYS[E.sl],t=E.team,v=$("enumber").value.trim(),p={name:plain($("ename").value),number:/^\d{1,2}$/.test(v)?+v:null,skin:E.skin};
 p.image=E.changed&&E.img?shot():E.stored||null;
 const r=await post("/api/custom",doc({[t]:{[k]:p}}));
 if(!r.ok){const o={};let other="";for(const x of r.errors){const f=x.where.split(".")[2];const say=x.text.charAt(0).toUpperCase()+x.text.slice(1);if(f==="name"||f==="number")o[f]=say;else other=x.where?"Picture "+x.text:x.text}complain(o);if(other)toast(other);return}
 took(r);hide();render()};
$("eback").onclick=async()=>{const r=await post("/api/custom",doc({[E.team]:{[KEYS[E.sl]]:null}}));if(!r.ok){toast(r.errors[0].text);return}took(r);hide();render()};
for(const id of ["ename","enumber"]){$(id).onkeydown=e=>{if(e.key==="Enter")$("esave").click()};$(id).oninput=()=>{const f=$(id).closest(".f");f.classList.remove("bad");f.querySelector(".why").textContent=""}}

// --- The windows -----------------------------------------------------------------------------------------------
function show(id){hide(true);$(id).classList.add("show")}
function hide(keep){for(const m of document.querySelectorAll(".modal"))m.classList.remove("show");if(!keep)E=null}
for(const b of document.querySelectorAll("[data-close]"))b.onclick=()=>hide();
addEventListener("keydown",e=>{if(e.key==="Escape"){hide();close()}});
async function copy(t){try{await navigator.clipboard.writeText(t);return true}catch(e){}  // a phone on the network has no clipboard API
 const a=el("textarea");a.value=t;a.style.cssText="position:fixed;opacity:0";document.body.append(a);a.select();let ok=false;try{ok=document.execCommand("copy")}catch(e){}a.remove();return ok}

// What a document would do: its problems, or its changes and a button to take them.
function preview(box,text,r,whole){box.textContent="";const s=el("div","step");box.append(s);
 if(!r.ok){s.append(el("span","cap2","This needs fixing first"));const d=el("div","diff err");for(const x of r.errors){const l=el("div");l.append(el("b","",x.where||"The answer"),el("span","",x.text));d.append(l)}s.append(d);
  const b=el("button","","Copy the problems for your AI");b.onclick=async()=>toast(await copy("That JSON has problems. Fix all of them and answer with the whole corrected document:\n"+r.errors.map(x=>"- "+(x.where?x.where+" ":"")+x.text).join("\n"))?"Copied":"Couldn't copy");s.append(b);return}
 if(whole!==null){const l=el("label","check"),i=el("input");i.type="checkbox";i.checked=whole;i.onchange=async()=>{const w=i.checked;preview(box,text,await post("/api/check"+(w?"?replace=1":""),text),w)};l.append(i,el("span","","Replace my whole custom roster with this one"));s.append(l)}
 const n=r.changes.length,in_=new Set(r.changes.map(c=>c.team));s.append(el("span","cap2",n?n+(n===1?" change":" changes")+(in_.size>1?" in "+in_.size+" teams":""):"Nothing would change"));
 const cut=r.warnings.find(x=>!x.where&&x.text.startsWith("The answer stops"));if(cut)s.append(el("div","why",cut.text));
 const here=Object.keys(r.sent||{}).filter(t=>r.sent[t]>=STARTERS),left=here.length>1&&$("ai").classList.contains("show")&&league()?D.teams.filter(t=>!got.has(t)&&!here.includes(t)):[];
 if(left.length)s.append(rest(left));if(!n)return;
 const say=(p,k)=>p?`#${p.number} ${p.name}, ${p.skin}${p.image?", with a picture":""}`:KEYS.indexOf(k)<STARTERS?"this week's player":"no one of yours",d=el("div","diff");
 for(const c of r.changes){const l=el("div");l.append(el("b","",name(c.team)+" "+c.slot));const v=el("span");v.append(el("s","",say(c.from,c.slot)),document.createTextNode(" → "+say(c.to,c.slot)));l.append(v);d.append(l)}s.append(d);
 const ws=r.warnings.filter(x=>x!==cut);if(ws.length){const w=el("div","note");w.textContent=ws.slice(0,8).map(x=>(x.where?x.where+" ":"")+x.text).join(" · ")+(ws.length>8?` · and ${ws.length-8} more`:"");s.append(w)}
 const b=el("button","go","Use "+(n===1?"it":"these"));b.onclick=async()=>{b.disabled=true;const q=await post("/api/custom"+(whole?"?replace=1":""),text);if(!q.ok){preview(box,text,q,whole);return}
  if(league()){for(const t of here)got.add(t);keepGot()}
  took(q);if(!customs(cur)){const f=q.changes.find(c=>c.to);if(f)cur=f.team}box.textContent="";$("answer").value="";hide();render();toast(n+(n===1?" player":" players")+" changed. Lock in to play")};s.append(b)}

// The ready-made requests (custom_roster.h) with the blanks filled in; the text stays yours to change before you copy it.
let kind="alltime";
const league=()=>$("aiteams").value==="*";
// A whole league comes in steps: the teams used since its request was copied, and a request for the ones still missing, for a chat
// that stopped for good.
const got=new Set((sessionStorage.getItem("got")||"").split(",").filter(Boolean)),keepGot=()=>sessionStorage.setItem("got",[...got].join(","));
function rest(left){const p=el("div","rest");p.append(el("p","note",(left.length===1?"One team":left.length+" teams")+" still to come"+(left.length>8?"":": "+left.map(name).join(", "))+". Say \"next\" in your chat. If it has stopped for good, use these and start a new chat:"));
 const b=el("button","","Copy a request for "+(left.length===1?"that team":"those "+left.length+" teams"));b.onclick=async()=>{if(!ready())return;chatText(left)};p.append(b);return p}
async function chatText(teams){let t;try{const r=await fetch("/api/chat",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({teams,wish:$("wish").value.trim(),fresh:kind!=="other",league:league()&&kind!=="game",steps})});if(!r.ok)throw 0;t=await r.text()}catch(e){toast("New Blitz didn't answer");return}
 toast(await copy(t)?"Copied. Paste it into your chat":"Couldn't copy")}
const EGS=["Make this team my family: Dad is the quarterback, number 12, and the dog kicks","Every team is a different animal, big ones on the line, and the dog always kicks"];
function openAi(all){const s=$("aiteams");s.textContent="";for(const [v,t] of [["*","All "+D.teams.length+" teams"],...D.teams.map(f=>[f,name(f)])]){const o=el("option","",t);o.value=v;s.append(o)}s.value=all?"*":cur;
 kinds();$("airesult").textContent="";show("ai")}
function kinds(){const k=$("kinds"),all=league();if(all&&kind==="game")kind="season";k.textContent="";k.classList.toggle("three",all);$("aititle").textContent=all?"Make a whole pack with AI":"Make a team with AI";$("wish").placeholder=EGS[all?1:0];
 for(const {id,label} of [...D.ready,{id:"other",label:"Anything else"}]){if(all&&id==="game")continue;const b=el("button",kind===id?"on":"",all&&id==="alltime"?"All-time teams":label);b.setAttribute("aria-pressed",kind===id);b.onclick=()=>{if(kind!=="other"&&id==="other")$("wish").value="";kind=id;kinds();if(id==="other")$("wish").focus()};k.append(b)}
 $("yearrow").style.display=kind==="season"?"":"none";$("teamrow").style.display=kind==="game"?"none":"";$("gamerow").style.display=kind==="game"?"":"none";ask()}
let steps=localStorage.getItem("steps")!=="0";
function how(){for(const b of $("howkinds").children){const on=!!b.dataset.s===steps;b.classList.toggle("on",on);b.setAttribute("aria-pressed",on)}
 $("hownote").textContent=steps?'Eight teams an answer. Say "next" until you have all '+D.teams.length+". If the chat dies, you keep what it has given you.":"Quicker when it works. Some AIs do the whole league in one go. Others keep digging until the chat runs out, and you can lose everything."}
for(const b of $("howkinds").children)b.onclick=()=>{steps=!!b.dataset.s;localStorage.setItem("steps",steps?"1":"0");how()};
function ask(){const all=league(),r=D.ready.find(x=>x.id===kind);$("how").style.display=all&&kind!=="game"?"":"none";how();if(!r)return;
 $("wish").value=(all?r.league:r.text.replace("{team}",name($("aiteams").value))).replace("{year}",$("year").value).replace("{game}",$("game").value.trim()||$("game").placeholder)}
for(const id of ["year","game"])$(id).oninput=ask;$("aiteams").oninput=kinds;
function ready(){if(kind==="season"&&!/^(19[2-9]\d|20\d\d)$/.test($("year").value)){toast("Which season? Type its year");$("year").focus();return false}
 if(kind==="game"&&!$("game").value.trim()&&$("wish").value.includes($("game").placeholder)){toast("Say which game first");$("game").focus();return false}
 if(!$("wish").value.trim()){toast("Say what you want first");$("wish").focus();return false}return true}
$("aicopy").onclick=()=>{if(!ready())return;if(league()){got.clear();keepGot()}chatText(league()?[]:[$("aiteams").value])};
$("hintcopy").onclick=async()=>{if(!ready())return;const v=$("aiteams").value;
 toast(await copy("Read "+location.origin+"/ai, then make this custom roster"+(kind==="other"?" ("+(v==="*"?"every team":name(v))+")":"")+": "+$("wish").value.trim())?"Copied. Paste it to your AI":"Couldn't copy")};
async function readAnswer(t){const box=$("airesult");box.textContent="";preview(box,t,await post("/api/check",t),null);box.scrollIntoView({behavior:"smooth",block:"nearest"})}
$("aicheck").onclick=()=>{const t=$("answer").value;if(!t.trim()){toast("Paste the answer first");return}readAnswer(t)};
$("answer").onpaste=()=>setTimeout(()=>{if($("answer").value.includes("}"))readAnswer($("answer").value)});
// The file an AI made, or several with a part each: a roster, or a zip with photos in it.
async function answerFiles(f){if(f.some(x=>/\.zip$/i.test(x.name)||/^image\//.test(x.type))){takeFiles(f,$("airesult"));return}readAnswer((await Promise.all(f.map(x=>x.text()))).join("\n"))}
$("aopen").onclick=()=>$("afile").click();$("afile").onchange=e=>{const f=[...e.target.files];e.target.value="";if(f.length)answerFiles(f)};

function openShare(){const n=D.teams.reduce((a,f)=>a+customs(f),0);$("sharenote").textContent=n?`One file with your ${n} custom player${n===1?"":"s"}, pictures and all.`:"You have no custom players yet.";$("export").disabled=!n;$("fileresult").textContent="";show("share")}
$("export").onclick=()=>{const a=el("a");a.href="/api/export";a.download="new-blitz-custom-roster.json";document.body.append(a);a.click();a.remove()};
$("ropen").onclick=()=>$("rfile").click();
$("rfile").onchange=async e=>{const f=e.target.files[0];e.target.value="";if(!f)return;if(/\.zip$/i.test(f.name)){takeFiles([f],$("fileresult"));return}const t=await f.text();preview($("fileresult"),t,await post("/api/check?replace=1",t),true)};

// --- Many photos at once: a zip (or loose files) named by team and slot, BUF/QB.jpg ------------------------------
function openPhotos(){const f=cur;$("tree").textContent=`photos.zip\n  ${f}/QB.jpg\n  ${f}/WR1.jpg\n  ${f}/K.png\n  ${D.teams.find(t=>t!==f)}/QB.jpg\n  roster.json   (if you have one)`;
 const c=$("codes");c.textContent="";for(const t of D.teams){const l=el("div");l.append(el("b","",t),document.createTextNode(" "+name(t)));c.append(l)}
 $("slotlist").textContent="Slots: "+KEYS.slice(0,STARTERS).join(", ")+"; on the bench "+KEYS.slice(STARTERS).join(", ")+". Loose photos work too, with the team in the name: "+f+"-QB.jpg.";$("photoresult").textContent="";$("whose").textContent=photoTeams().length===1?name(photoTeams()[0]):"your "+photoTeams().length+" custom teams";show("photos")}
const photoTeams=()=>{const t=D.teams.filter(customs);return t.length?t:[cur]};
$("pcopy").onclick=async()=>{let t;try{const r=await fetch("/api/chat",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify({photos:true,teams:photoTeams()})});if(!r.ok)throw 0;t=await r.text()}catch(e){toast("New Blitz didn't answer");return}
 toast(await copy(t)?"Copied. Give your chat this and the photos":"Couldn't copy")};
$("phint").onclick=async()=>toast(await copy("Read "+location.origin+"/ai, then help me add photos to my custom roster ("+photoTeams().map(name).join(", ")+"). Ask me where my photos are, or which ones to find.")?"Copied. Paste it to your AI":"Couldn't copy");
const BIG=40e6,badZip="That zip can't be read. Try making it again";
async function inflate(data){const rd=new Blob([data]).stream().pipeThrough(new DecompressionStream("deflate-raw")).getReader(),parts=[];let n=0;
 for(;;){const {done,value}=await rd.read();if(done)break;n+=value.length;if(n>BIG){rd.cancel();throw "is too big"}parts.push(value)}return new Blob(parts)}
async function unzip(file){const buf=await file.arrayBuffer(),v=new DataView(buf),n=buf.byteLength,out=[];let e=n-22;
 while(e>=0&&e>n-65600&&v.getUint32(e,true)!==0x06054b50)e--;if(e<0||v.getUint32(e,true)!==0x06054b50)throw badZip;
 let left=v.getUint16(e+10,true),at=v.getUint32(e+16,true);if(left===0xffff||at===0xffffffff)throw "That zip is too big. Split it in two";
 for(;left--;){if(at+46>n||v.getUint32(at,true)!==0x02014b50)throw badZip;
  const u=o=>v.getUint16(at+o,true),how=u(10),size=v.getUint32(at+20,true),nl=u(28),off=v.getUint32(at+42,true),nm=new TextDecoder().decode(new Uint8Array(buf,at+46,nl));
  if(u(8)&1)throw "That zip has a password. Make one without";
  at+=46+nl+u(30)+u(32);if(nm.endsWith("/")||/(^|\/)(__MACOSX\/|\.)/.test(nm))continue;
  if(off+30>n)throw badZip;const from=off+30+v.getUint16(off+26,true)+v.getUint16(off+28,true);if(from+size>n)throw badZip;
  const data=new Uint8Array(buf,from,size);out.push({name:nm,get:async()=>{if(how===8)return inflate(data);if(how!==0)throw "is packed in a way this can't open";return new Blob([data])}})}
 return out}
// "x/BUF/QB.jpg", "BUF-QB.png", "Buffalo Bills/wr 1 Doe.jpg" -> ["BUF","QB"]
function whereIs(path){let t=path.replace(/\.[^.\/]*$/,"").toUpperCase();for(const f of D.teams)t=t.replace(name(f).toUpperCase(),f);
 const m=[...t.matchAll(/(?:^|[\/\\ _.-])([A-Z]{2,3})[\/\\ _.-]+(QB2?|RB2?|K|(?:OL|DL|WR|DB)[ _-]?[1-4]|LB[ _-]?[1-3])(?=$|[ _.-])/g)].find(m=>D.teams.includes(m[1]));
 return m?[m[1],m[2].replace(/[ _-]/,"")]:null}
async function cropped(blob){const i=await createImageBitmap(blob),c=document.createElement("canvas");c.width=W;c.height=H;const x=c.getContext("2d"),k=Math.max(W/i.width,H/i.height),w=i.width*k,h=i.height*k;
 x.fillStyle="#18284e";x.fillRect(0,0,W,H);x.imageSmoothingQuality="high";x.drawImage(i,(W-w)/2,(H-h)/4,w,h);return c.toDataURL("image/jpeg",.92)}
function standing(t,k){const o=mine[t]?.[k];if(o)return {name:o.name,number:o.number,skin:o.skin};const p=weekly(t,KEYS.indexOf(k));return p&&p.number>=0?{name:plain(p.last),number:p.number,skin:p.skin>=0?toneOf(p.skin):"medium"}:null}
async function takeFiles(files,box){box.textContent="";const s=el("p","note","Reading…");box.append(s);let all=[],teams={},had=false;const left=[],shown=[];
 try{for(const f of files){if(/\.zip$/i.test(f.name))all.push(...await unzip(f));else all.push({name:f.name,get:async()=>f})}}catch(e){s.textContent=typeof e==="string"?e:badZip;return}
 for(const f of all.filter(f=>/\.json$/i.test(f.name))){const text=await (await f.get()).text().catch(()=>"");let d=null;try{d=JSON.parse(text)}catch(e){}
  if(!d||typeof d.teams!=="object"||!d.teams){left.push(f.name+" isn't a roster file");continue}had=true;for(const t in d.teams){teams[t]={...teams[t]};for(const [k,p] of Object.entries(d.teams[t]||{}))teams[t][k]=Array.isArray(p)?{name:p[0],number:p[1],skin:p[2]||"medium"}:p}}
 for(const f of all.filter(f=>!/\.json$/i.test(f.name))){const w=whereIs(f.name);if(!w){left.push(f.name+" doesn't say which team and slot");continue}
  const [t,k]=w,p=teams[t]?.[k]||standing(t,k);if(!p){left.push(f.name+" has no player to go on");continue}
  try{const image=await cropped(await f.get());(teams[t]||(teams[t]={}))[k]={...p,image};const old=shown.findIndex(x=>x.t===t&&x.k===k);if(old>=0){shown.splice(old,1);left.push("More than one photo for "+t+" "+k+": "+f.name+" is the one used")}shown.push({t,k,image,who:p.name})}
  catch(e){left.push(f.name+(typeof e==="string"?" "+e:" isn't a picture this browser can open"))}}
 box.textContent="";const add=()=>{if(shown.length){const g=el("div","thumbs");for(const x of shown){const d=el("div"),i=el("img");i.src=x.image;i.alt="";d.append(i,document.createTextNode(`${x.t} ${x.k} ${x.who}`));g.append(d)}box.append(g)}
  if(left.length){const w=el("div","note");w.append(el("b","","Left out or worth a look:"));for(const x of left.slice(0,20))w.append(el("div","",x));if(left.length>20)w.append(el("div","",`and ${left.length-20} more`));box.append(w)}};
 add();if(!Object.keys(teams).length){box.append(el("p","note","Nothing in there could be used."));return}
 const rest=el("div");box.append(rest);const text=JSON.stringify(doc(teams));preview(rest,text,await post("/api/check",text),had?false:null);rest.scrollIntoView({behavior:"smooth",block:"nearest"})}
$("zopen").onclick=()=>$("zfile").click();$("zfile").onchange=e=>{const f=[...e.target.files];e.target.value="";if(f.length)takeFiles(f,$("photoresult"))};

// --- In and out ------------------------------------------------------------------------------------------------
function done(t,x){over=true;$("dtitle").textContent=t;$("dtext").textContent=x;$("done").style.display="flex"}
$("lock").onclick=async()=>{const c={};for(const f of touched)c[f]=crews[f]||{};
 const as=mode===2&&!chose&&!D.teams.some(customs)?D.lineups:mode;  // it opens on Custom: with nobody made, Lineups stays as it was
 const r=await post("/lockin",{lineups:as,crews:c});
 if(!r.ok){toast(r.errors?r.errors[0].text:"Couldn't save");return}
 done("Locked in","Back to the game: "+(as===2?"your custom rosters":as===1?"full-strength lineups":"this week's lineups")+" and your picks play from the next game. You can close this tab.")};
$("cancel").onclick=async()=>{if((touched.size||revision!==D.revision||D.unsaved)&&!confirm("Close without saving? Your changes will be lost."))return;await post("/close",{});done("Closed","Nothing was changed. You can close this tab.")};
// What an AI on this computer sends shows up here by itself.
setInterval(async()=>{if(over||!D||document.hidden)return;try{const r=await(await fetch("/api/revision")).json();if(r.revision===revision)return;const s=await(await fetch("/api/state")).json();mine=s.custom.teams;revision=s.revision;if(mode!==2){mode=2}render();toast("Your custom roster was updated")}catch(e){}},2000);
fetch("/data").then(r=>r.json()).then(d=>{D=d;NAMES=d.names||{};crews=d.crews||{};mine=d.custom.teams;revision=d.revision;mode=2;D.teams.sort((a,b)=>name(a).localeCompare(name(b)));for(const k of Object.keys(crews))if(k.startsWith("PRO_"))delete crews[k];
 cur=D.teams[0];render();if(d.unsaved)toast("Your unfinished custom roster is here")}).catch(()=>{$("team").textContent="New Blitz didn't answer. Open the Roster Editor again from the game."});
</script></body></html>
)HTML";
        return page;
    }
}
