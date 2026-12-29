// Opens the OBS pages in Chromium over a picture, like a Browser source over video. Usage: node web_test.js bg.png outdir
const {chromium}=require('playwright'),fs=require('fs'),bg=fs.readFileSync(process.argv[2]).toString('base64'),out=process.argv[3];
(async()=>{const b=await chromium.launch();const p=await b.newPage({viewport:{width:1000,height:700}});
 let n=0,bytes=0;p.on('response',r=>{if(r.url().includes('/frame')&&r.status()===200)n++});
 const u='http://127.0.0.1:6161';
 await p.goto(u+'/graph');await p.waitForTimeout(500);n=0;await p.waitForTimeout(3000);console.log('graph page frames/s',(n/3).toFixed(0));
 await p.setContent(`<body style="margin:0;background:url(data:image/png;base64,${bg})"><style>iframe{border:0;position:absolute}</style>
 <iframe src="${u}/" style="left:20px;top:20px;width:440px;height:420px"></iframe><iframe src="${u}/meter" style="left:500px;top:20px;width:480px;height:190px"></iframe>
 <iframe src="${u}/graph" style="left:500px;top:240px;width:480px;height:260px"></iframe><iframe src="${u}/meter" style="left:20px;top:470px;width:220px;height:100px"></iframe>`);
 await p.waitForTimeout(1500);for(let i=0;i<+(process.argv[4]||1);i++){await p.screenshot({path:`${out}/o_web${i}.png`});await p.waitForTimeout(3500)}await b.close()})();
