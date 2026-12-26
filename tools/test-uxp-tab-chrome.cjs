'use strict';
const assert = require('assert');
const createTabChrome = require('../uxp/offline-probe/src/tab-chrome.js');

function makeMockPs({ optionsChecked = true, toolsChecked = true, optionsEnabled = true, toolsEnabled = true, flipBeforeModal = null, useLocalizedOnly = false } = {}) {
  const state = {
    1111: { checked: optionsChecked, enabled: optionsEnabled },
    1194: { checked: toolsChecked, enabled: toolsEnabled },
  };
  const calls = { modal: 0, menuBarReads: 0, performed: [] };
  const ps = {
    action: {
      async batchPlay(commands) {
        return commands.map(cmd => {
          if (cmd._obj === 'get' && cmd._target?.[0]?._property === 'menuBarInfo') {
            calls.menuBarReads++;
            return {
              menuBarInfo: {
                submenu: [
                  {
                    name: useLocalizedOnly ? '' : 'Window',
                    title: '窗口(&W)',
                    submenu: [
                      { name: useLocalizedOnly ? '' : 'Tool Presets', title: '工具预设', command: 4210, checked: false },
                      { name: useLocalizedOnly ? '' : 'Options', title: '选项', command: 1111, checked: true },
                      { name: useLocalizedOnly ? '' : 'Tools', title: '工具', command: 1194, checked: true },
                    ],
                  },
                ],
              },
            };
          }
          if (cmd._obj === 'uiInfo' && cmd.command === 'getCommandEnabled') {
            const entry = state[cmd.commandID];
            return { result: { commandID: cmd.commandID, enabled: entry.enabled, checked: entry.checked } };
          }
          throw Error('Unexpected command: ' + JSON.stringify(cmd));
        });
      },
    },
    core: {
      async executeAsModal(fn) {
        calls.modal++;
        if (flipBeforeModal) flipBeforeModal(state);
        return fn({ isCancelled: false });
      },
      async performMenuCommand({ commandID }) {
        calls.performed.push(commandID);
        state[commandID].checked = !state[commandID].checked;
        return true;
      },
    },
  };
  return { ps, state, calls };
}

(async () => {
  // 1. Both already checked -> no executeAsModal, no performMenuCommand.
  {
    const { ps, calls } = makeMockPs({ optionsChecked: true, toolsChecked: true });
    const chrome = createTabChrome(ps);
    const res = await chrome.restoreTabChrome();
    assert.deepStrictEqual(res, { checked: true, restored: [], options_checked: true, tools_checked: true });
    assert.strictEqual(calls.modal, 0);
    assert.deepStrictEqual(calls.performed, []);
    // Second call uses cached menuBarInfo IDs.
    await chrome.restoreTabChrome();
    assert.strictEqual(calls.menuBarReads, 1);
  }

  // 2. Both unchecked (e.g. leaked Tab + Shift+Tab) -> checks both and verifies final state.
  {
    const { ps, state, calls } = makeMockPs({ optionsChecked: false, toolsChecked: false });
    const chrome = createTabChrome(ps);
    const res = await chrome.restoreTabChrome();
    assert.deepStrictEqual(res, { checked: true, restored: ['options', 'tools'], options_checked: true, tools_checked: true });
    assert.strictEqual(calls.modal, 1);
    assert.deepStrictEqual(calls.performed, [1111, 1194]);
    assert.strictEqual(state[1111].checked, true);
    assert.strictEqual(state[1194].checked, true);
  }

  // 3. Only Options unchecked -> never touches Tools.
  {
    const { ps, state, calls } = makeMockPs({ optionsChecked: false, toolsChecked: true });
    const chrome = createTabChrome(ps);
    const res = await chrome.restoreTabChrome();
    assert.deepStrictEqual(res, { checked: true, restored: ['options'], options_checked: true, tools_checked: true });
    assert.deepStrictEqual(calls.performed, [1111]);
    assert.strictEqual(state[1111].checked, true);
    assert.strictEqual(state[1194].checked, true);
  }

  // 4. Race protection: unchecked before modal, user restores before modal begins -> never toggles off.
  {
    const { ps, state, calls } = makeMockPs({
      optionsChecked: false,
      toolsChecked: false,
      flipBeforeModal: s => { s[1111].checked = true; s[1194].checked = true; },
    });
    const chrome = createTabChrome(ps);
    const res = await chrome.restoreTabChrome();
    assert.deepStrictEqual(res, { checked: true, restored: [], options_checked: true, tools_checked: true });
    assert.strictEqual(calls.modal, 1);
    assert.deepStrictEqual(calls.performed, []);
    assert.strictEqual(state[1111].checked, true);
    assert.strictEqual(state[1194].checked, true);
  }

  // 5. Localized-only fallback works when canonical English name is absent.
  {
    const { ps, calls } = makeMockPs({ optionsChecked: true, toolsChecked: false, useLocalizedOnly: true });
    const chrome = createTabChrome(ps);
    const res = await chrome.restoreTabChrome();
    assert.deepStrictEqual(res, { checked: true, restored: ['tools'], options_checked: true, tools_checked: true });
    assert.deepStrictEqual(calls.performed, [1194]);
  }

  {
    const {ps,state,calls}=makeMockPs({optionsChecked:false,toolsChecked:false});
    ps.core.performMenuCommand=async ({commandID})=>{
      calls.performed.push(commandID);
      state[1111].checked=state[1194].checked=true;
      return true;
    };
    const receipt=await createTabChrome(ps).restoreTabChrome();
    assert.deepEqual(calls.performed,[1111]);
    assert.equal(receipt.tools_checked,true);
  }
  {
    const {ps}=makeMockPs({optionsChecked:false,toolsChecked:true});
    ps.core.performMenuCommand=async ()=>true;
    const receipt=await createTabChrome(ps).restoreTabChrome();
    assert.deepEqual(receipt.restored,[]);
    assert.equal(receipt.options_checked,false);
  }
  console.log('PASS tab-chrome: live uiInfo check, modal double-check, no-op when visible, localized fallback');
})().catch(error => {
  console.error(error);
  process.exit(1);
});
