import test from 'node:test';
import assert from 'node:assert/strict';
import { privacyHeaders, setPrivacyGrant, api } from '../web/api.js';
import { shouldAskForApproval } from '../web/privacy.js';

test('request approval only for new arrivals to a protected host', () => {
  const active = {privacySupported:true, privacyActive:true};
  assert.equal(shouldAskForApproval(active,false),true);
  assert.equal(shouldAskForApproval(active,true),false);
  assert.equal(shouldAskForApproval({},false),false);
  assert.equal(shouldAskForApproval({...active,privacyActive:false},false),false);
});
test('privacy grant stays in memory and is sent only to relative host API routes', async t => {
  const seen = [];
  t.mock.method(globalThis,'fetch',async (url,opts) => {
    seen.push(opts.headers['X-Privacy-Grant']);
    return new Response('{}');
  });
  assert.deepEqual(privacyHeaders(),{});
  setPrivacyGrant('mock');
  await api('/api/privacy','POST',{action:'poll'});
  await api('https://example.invalid/api/privacy','POST',{});
  setPrivacyGrant('');
  await api('/api/privacy','POST',{});
  assert.deepEqual(seen,['mock',undefined,undefined]);
});
