// The page a phone gets from the PS5's "Add your ROM" QR code (rom_upload.cpp). No outside files: the phone may have no
// internet. No `accept` on the file input: iPhones and some Android pickers grey out .z64 and .n64 with one.
#pragma once
inline constexpr const char* rom_upload_page_html = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<meta name="robots" content="noindex"><title>New Blitz: Add Your ROM</title>
<style>
*{box-sizing:border-box}
html{background:#071231;color:#f2f2f2;font:17px/1.45 -apple-system,system-ui,Roboto,"Segoe UI",sans-serif}
body{margin:0;min-height:100vh;min-height:100dvh;display:flex;align-items:center;justify-content:center;padding:24px max(20px,env(safe-area-inset-left)) calc(24px + env(safe-area-inset-bottom))}
main{width:100%;max-width:440px}
h1{margin:0;color:#f6d400;font-size:34px;line-height:1.1;font-weight:900;font-style:italic;text-transform:uppercase}
hr{height:4px;border:0;margin:12px 0 18px;background:linear-gradient(90deg,#e8402a,#f6d400 60%,transparent)}
p{margin:0 0 16px}
.small{color:#b8c4da;font-size:15px}
button{width:100%;min-height:60px;border:2px solid #f6d400;border-radius:8px;background:#d62f3f;color:#fff;font-family:inherit;font-size:19px;font-weight:800;line-height:1.2;margin:6px 0 18px}
button:active{background:#a92331}
button:focus-visible{outline:3px solid #8feff5;outline-offset:3px}
.bar{height:14px;border-radius:7px;background:#16264f;overflow:hidden;margin:4px 0 14px}
.bar i{display:block;height:100%;width:0;background:#f6d400}
.bad{border-left:4px solid #e8402a;padding-left:12px}
[hidden]{display:none!important}
</style></head><body><main>
<h1 id="title">Add your ROM</h1><hr>
<div id="pick">
<p id="problem" class="bad" role="alert" hidden></p>
<p id="lead">Pick your NFL Blitz 2000 ROM: the USA cartridge, as a .z64, .n64, .v64 or .zip file.</p>
<button id="choose" type="button">Choose ROM</button>
<p id="ios" class="small" hidden>Tap <b>Choose Files</b> to find it in the Files app.</p>
<p class="small">It goes straight to your PS5 over your own network, not to the internet.</p>
<input id="file" type="file" hidden>
</div>
<div id="send" hidden>
<p id="what" role="status">Sending…</p><div class="bar"><i id="fill"></i></div>
<p class="small">Keep this page open until it's done.</p>
</div>
<div id="done" hidden role="status"><p>Your PS5 has the ROM. Look at the TV to finish setting up.</p><p class="small">You can close this page.</p></div>
</main><script>
(function(){
var $=function(i){return document.getElementById(i)},here=location.pathname.replace(/\/+$/,''),busy=false;
if(/iPhone|iPad|iPod/.test(navigator.userAgent)||(navigator.platform==='MacIntel'&&navigator.maxTouchPoints>1))$('ios').hidden=false;
function show(w){['pick','send','done'].forEach(function(i){$(i).hidden=i!==w})}
function bad(m){busy=false;$('file').value='';$('problem').textContent=m;$('problem').hidden=false;$('lead').hidden=true;$('title').textContent="That didn't work";$('choose').textContent='Choose Another File';show('pick')}
$('choose').onclick=function(){$('file').click()};
$('file').onchange=function(){
 var f=$('file').files[0];if(!f||busy)return;
 if(f.size===0)return bad("That file is empty. If it's in the cloud, download it to your phone first.");
 if(f.size>67108864)return bad("That file is too big to be NFL Blitz 2000, which is 16 MB.");
 busy=true;$('title').textContent='Add your ROM';$('what').textContent='Sending '+f.name;$('fill').style.width='0';show('send');
 var x=new XMLHttpRequest();
 x.open('POST',here+'/rom?name='+encodeURIComponent(f.name.slice(-80)));
 x.setRequestHeader('Content-Type','application/octet-stream');
 x.upload.onprogress=function(e){if(e.lengthComputable){var p=Math.round(100*e.loaded/e.total);$('fill').style.width=p+'%';if(p>=100)$('what').textContent='Checking the ROM…'}};
 x.onload=function(){var r=null;try{r=JSON.parse(x.responseText)}catch(e){}
  if(r&&r.ok){busy=false;$('title').textContent="You're set";show('done')}
  else bad(r&&r.message?r.message:"The PS5 couldn't take that file. Scan the code on the TV again.")};
 x.onerror=x.onabort=function(){bad("Your phone lost the PS5. Check that both are on the same network, then scan the code on the TV again.")};
 x.send(f)};
})();
</script></body></html>
)HTML";
