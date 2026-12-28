import { api, setPrivacyGrant, privacyHeaders } from './api.js';

const text = (zh, en) => navigator.language?.startsWith('zh') ? zh : en;
let enabled = false, snapshot = {}, timer, busy = false, connected = false;
const call = (action, id) => api('/api/privacy', 'POST', { action, id });
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
export function privacyActive() { return enabled; }
export function shouldAskForApproval(status, hasGrant) {
  return Boolean(status.privacySupported && status.privacyActive && !hasGrant);
}
function choice(title, description, items) {
  return new Promise(resolve => {
    const box = document.createElement('dialog');
    for (const key of ['keydown','keyup']) box.addEventListener(key,e=>e.stopPropagation());
    box.className = 'privacy-dialog';
    const heading = document.createElement('h2');
    heading.textContent = title;
    const info = document.createElement('p');
    info.textContent = description;
    box.append(heading, info);
    for (const [value, label] of items) {
      const button = document.createElement('button');
      button.type = 'button';
      button.textContent = label;
      button.onclick = () => box.close(value);
      box.append(button);
    }
    box.onclose = () => { box.remove(); resolve(box.returnValue); };
    document.body.append(box);
    box.showModal();
  });
}
function apply(state) {
  snapshot = state;
  enabled = Boolean(state.active || state.pending || state.reconnecting);
  const btn = document.getElementById('privacyButton');
  if (!btn) return;
  btn.setAttribute('aria-pressed', String(enabled));
  btn.title = enabled ? text('隐私模式已开启','Privacy on') : text('隐私模式','Privacy mode');
  btn.setAttribute('aria-label',btn.title);
  btn.classList.toggle('privacy-request',Boolean(state.requests?.length || state.nominated));
}
async function start() {
  let state = await call('start');
  if (state.grant) setPrivacyGrant(state.grant);
  if (state.fallback) {
    const result = await choice(text('无法启用隐私模式','Privacy unavailable'),
      text('继续普通连接会让现场人员看到桌面。','Anyone near this computer may see the desktop.'),
      [['cancel',text('取消连接','Cancel')],['retry',text('重试','Retry')],['ordinary',text('普通连接','Connect normally')]]);
    if (result === 'ordinary') {
      await call('ordinary');
      if (!connected) setPrivacyGrant('');
      apply({});
      return true;
    }
    if (result === 'retry') return start();
    await call('cancel');
    setPrivacyGrant('');

    return false;
  }
  apply(state);
  return enabled;
}
export async function preparePrivacy(host) {
  const btn = document.getElementById('privacyButton');
  if (btn) btn.hidden = !host.privacySupported;
  if (!host.privacySupported) return true;
  const hasGrant = Boolean(privacyHeaders()['X-Privacy-Grant']);
  if (shouldAskForApproval(host,hasGrant)) {
    if (!confirm(text('隐私会话进行中。向主控申请加入？','Request access from the current controller?'))) return false;
    let state = await call('join');
    setPrivacyGrant(state.grant);
    for (let n=0; n<31 && state.pending; ++n) {
      await sleep(1000);
      state = await call('poll');
    }
    apply(state);
    return state.active && !state.pending;
  }
  if (host.privacyActive) { apply(await call('poll')); return enabled; }
  setPrivacyGrant('');
  apply({});
  const normal = ['normal',text('普通连接','Normal')];
  const privateChoice = ['private',text('隐私连接','Private')];
  const answer = await choice(text('连接方式','Connection mode'),
    text('隐私模式暂停物理显示，已在线设备保留权限。会话结束时先恢复显示再锁屏，现场可能看到桌面。','Privacy pauses physical displays. Existing viewers keep access. Displays return before locking, so the desktop may be visible.'),
    host.privacyDefault ? [privateChoice,normal] : [normal,privateChoice]);
  if (answer === 'private') return start();
  return answer === 'normal';
}
async function menu() {
  if (!enabled) { await start(); return; }
  const state = await call('poll');
  apply(state);
  const options = [];
  if (state.nominated) options.push(['accept',text('接管主控','Accept handoff')],['reject',text('拒绝接管','Decline')]);
  for (const r of state.requests || []) {
    options.push(['approve:'+r.id,text('允许控制 ','Allow control ')+r.peer],
      ['deny:'+r.id,text('拒绝 ','Deny ')+r.peer]);
  }
  for (const m of state.members || []) options.push(['transfer:'+m.id,text('移交给 ','Transfer to ')+m.peer]);
  if (state.primary) options.push(['off',text('恢复物理显示','Restore physical displays')]);
  if (state.primary) options.push(['cancel',text('结束会话并锁屏','End session and lock')]);
  options.push(['close',text('返回','Back')]);
  const answer = await choice(text('隐私会话','Private session'),
    state.primary ? text('你是主控。只批准你认识的设备。','Only approve devices you recognize.') :
      text('由主控管理连接。','The primary manages this session.'),options);
  if (!answer || answer==='close') return;
  const [action,id] = answer.split(':');
  if (action==='off' && !confirm(text('现场人员将能看到你的桌面，继续？','Show the desktop on physical displays?'))) return;
  if (action==='cancel' && !confirm(text('断开所有连接？先恢复显示再锁屏，现场可能看到桌面。','Disconnect everyone? Displays return before locking and may show the desktop.'))) return;
  apply(await call(action,id));
  if (action==='cancel') {
    privacyDisconnected();
    setPrivacyGrant('');
    location.replace('about:blank');
  }
}
export function privacyConnected(grant) {
  connected=true;
  setPrivacyGrant(grant || '');
  clearInterval(timer);
  const button = document.getElementById('privacyButton');
  if (!button || button.hidden) return;
  const invoke = async fn => {
    if (busy) return;
    busy=true;
    try { await fn(); }
    catch (e) { alert(e.message); }
    finally { busy=false; }
  };
  button.onclick = () => invoke(menu);
  timer = setInterval(async () => {
    if (busy || !connected) return;
    try {
      const status=await api('/api/status');
      if (!status.privacyActive) { if (enabled) apply({}); return; }
      const next=await call('poll');
      if (busy || !connected) return;
      const prompt = (next.nominated && !snapshot.nominated) ||
        next.requests?.some(r=>!snapshot.requests?.some(p=>p.id===r.id));
      apply(next);
      if (prompt) await invoke(menu);
    } catch { /* Transport reconnect owns connection errors. */ }
  },2000);
}
export function privacyDisconnected() {
  connected=false;
  clearInterval(timer);
}
