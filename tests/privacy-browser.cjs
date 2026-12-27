// Browser contract test. No access to a real TailRemote host or desktop.
const {chromium}=require('playwright-core');
const assert=require('node:assert/strict');
(async()=>{
  const browser=await chromium.launch({channel:'msedge',headless:true});
  try {
    const page=await browser.newPage({locale:'zh-CN'});
    page.setDefaultTimeout(4000);
    let active=false, failed=false, requests=[], nominated=false;
    const calls=[];
    await page.route('**/*',async route=>{
      const req=route.request(), url=new URL(req.url());
      if(url.host!=='test.local') return route.abort();
      if(url.pathname==='/') return route.fulfill({contentType:'text/html',body:
        '<html lang="zh"><link rel="stylesheet" href="/style.css"><body><nav id="toolbar"><button id="privacyButton" hidden>Privacy</button></nav></body></html>'});
      if(url.pathname==='/api/status') return route.fulfill({json:{privacyActive:active}});
      if(url.pathname==='/api/privacy') {
        const {action}=req.postDataJSON();
        calls.push(action);
        if(action==='start') active=!failed;
        if(action==='approve') requests=[];
        if(action==='off') active=false;
        return route.fulfill({json:{active,primary:true,grant:'fixture',requests,nominated,fallback:failed && action==='start'}});
      }
      if(/^\/[a-z0-9-]+\.(js|css)$/.test(url.pathname))
        return route.fulfill({path:'web'+url.pathname});
      return route.abort();
    });
    await page.goto('http://test.local/');
    await page.evaluate(async()=>{window.ui=await import('/privacy.js');});
    const choose = label=>page.getByRole('button',{name:label,exact:true}).click();
    await page.evaluate(()=>{window.ready=ui.preparePrivacy({privacySupported:true,privacyDefault:true});});
    await choose('隐私连接');
    assert.equal(await page.evaluate(()=>window.ready),true);
    await page.evaluate(()=>ui.privacyConnected('fixture'));
    requests=[{id:'mock',peer:'test-device'}];
    await choose('允许控制 test-device');
    await page.waitForFunction(()=>!document.querySelector('dialog'));
    await page.waitForTimeout(150);
    await choose('隐私模式已开启');
    page.once('dialog',d=>d.accept());
    await choose('恢复物理显示');
    await page.waitForFunction(()=>!ui.privacyActive());
    await page.evaluate(()=>ui.privacyDisconnected());
    failed=true;
    await page.evaluate(()=>{window.ready=ui.preparePrivacy({privacySupported:true});});
    await choose('隐私连接');
    await choose('普通连接');
    assert.equal(await page.evaluate(()=>window.ready),true);
    assert.equal(await page.evaluate(()=>ui.privacyActive()),false);
    assert.deepEqual(calls.filter(c=>c!=='poll'),['start','approve','off','start','ordinary']);
    const viewer=await browser.newPage({locale:'zh-CN'});
    const errors=[];
    viewer.on('pageerror',e=>errors.push(e.message));
    await viewer.route('**/*',route=>{
      const url=new URL(route.request().url());
      if (url.host!=='test.local') return route.abort();
      if (url.pathname==='/') return route.fulfill({path:'web/index.html'});
      if (url.pathname==='/api/status') return route.fulfill({json:{
        privacySupported:true,privacyDefault:true,platform:'windows',displays:[],sessions:[],codecs:['H264']
      }});
      if (/^\/(?:i18n\/)?[\w.-]+\.(js|css|json|svg)$/.test(url.pathname)) return route.fulfill({path:'web'+url.pathname});
      return route.abort();
    });
    await viewer.goto('http://test.local/');
    await viewer.locator('dialog.privacy-dialog').waitFor({timeout:5000});
    assert.deepEqual(errors,[]);
    await viewer.getByRole('button',{name:'普通连接'}).click();
    await viewer.close();
    console.log('Edge: approval, privacy toggle and explicit fallback passed');
  } finally {await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1});
