// The page served to an OBS Browser source (shared by the Windows and Linux builds).
#pragma once

static const char WEB_PAGE[] = R"(<!DOCTYPE html><html><head><meta charset="utf-8"><title>UT61E overlay</title>
<style>html,body{margin:0;height:100%;overflow:hidden;background:transparent}canvas{display:block;width:100vw;height:100vh}</style>
</head><body><canvas id="c"></canvas><script>
const c=document.getElementById('c'),x=c.getContext('2d'),view=location.pathname.slice(1)||'both';let v=0;
const wait=ms=>new Promise(r=>setTimeout(r,ms));
(async()=>{for(;;){try{
 const w=Math.max(40,Math.round(innerWidth*devicePixelRatio)),h=Math.max(40,Math.round(innerHeight*devicePixelRatio));
 if(c.width!==w||c.height!==h){c.width=w;c.height=h;v=0}
 const r=await fetch(`/frame?view=${view}&w=${w}&h=${h}&v=${v}`,{cache:'no-store'});
 if(r.status===200){const b=new Uint8ClampedArray(await r.arrayBuffer());
  if(b.length===w*h*4){x.putImageData(new ImageData(b,w,h),0,0);v=r.headers.get('X-Version')}
  await new Promise(requestAnimationFrame)}
 else await wait(30)
}catch(e){x.clearRect(0,0,c.width,c.height);v=0;await wait(1000)}}})()
</script></body></html>)";
