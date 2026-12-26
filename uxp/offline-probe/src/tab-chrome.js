// Restore Photoshop's Window > Options and Window > Tools checkboxes when
// unchecked (e.g. after a bare Tab leaks past the hotkey hook).
// Always verifies live uiInfo state before toggling so checked bars are never hidden.
function createTabChrome(ps) {
  let cachedIds = null;

  async function batch(commands) {
    const result = await ps.action.batchPlay(commands, {});
    if (!Array.isArray(result) || result.length !== commands.length) {
      throw Error('PS 界面菜单状态返回的命令数不匹配');
    }
    for (let i = 0; i < result.length; i++) {
      if (!result[i] || result[i]._obj === 'error') {
        const r = result[i];
        throw Error(`Photoshop uiInfo (${r?.result ?? '?'}) ${r?.message || '未返回结果'}`);
      }
    }
    return result;
  }

  function cleanLabel(value) {
    return String(value || '').replace(/\(&[A-Za-z0-9]\)/g, '').replace(/&/g, '').trim();
  }

  function findWindowMenu(menuBarInfo) {
    const menus = menuBarInfo?.submenu;
    if (!Array.isArray(menus)) return null;
    const byName = menus.find(m => cleanLabel(m?.name).toLowerCase() === 'window');
    if (byName && Array.isArray(byName.submenu)) return byName.submenu;
    const byTitle = menus.find(m => /^(window|窗口)$/i.test(cleanLabel(m?.title)));
    return byTitle && Array.isArray(byTitle.submenu) ? byTitle.submenu : null;
  }

  async function menuIds() {
    if (cachedIds) return cachedIds;
    const [result] = await batch([{
      _obj: 'get',
      _target: [
        { _ref: 'property', _property: 'menuBarInfo' },
        { _ref: 'application', _enum: 'ordinal', _value: 'targetEnum' }
      ],
      _options: { dialogOptions: 'silent' }
    }]);
    const windowItems = findWindowMenu(result?.menuBarInfo);
    if (!windowItems) throw Error('无法定位 Photoshop 窗口菜单');
    const matchItem = (canonical, zh) => {
      const exact = windowItems.filter(item =>
        Number.isInteger(item?.command) && cleanLabel(item?.name).toLowerCase() === canonical
      );
      if (exact.length === 1) return exact[0].command;
      const localized = windowItems.filter(item =>
        Number.isInteger(item?.command) && cleanLabel(item?.title) === zh
      );
      if (localized.length === 1) return localized[0].command;
      return null;
    };
    const options = matchItem('options', '选项');
    const tools = matchItem('tools', '工具');
    if (!Number.isInteger(options) || !Number.isInteger(tools) || options === tools) {
      throw Error('无法核验 Photoshop「选项」或「工具」菜单命令');
    }
    cachedIds = { options, tools };
    return cachedIds;
  }

  async function readLiveStates(ids) {
    const order = ['options', 'tools'];
    const states = await batch(order.map(key => ({
      _obj: 'uiInfo',
      _target: { _ref: 'application', _enum: 'ordinal', _value: 'targetEnum' },
      command: 'getCommandEnabled',
      commandID: ids[key]
    })));
    const live = {};
    for (let i = 0; i < order.length; i++) {
      const key = order[i];
      const info = states[i]?.result;
      if (info?.commandID !== ids[key] || typeof info?.checked !== 'boolean') {
        throw Error('PS 选项/工具栏实时勾选状态不可用');
      }
      live[key] = {
        command: ids[key],
        checked: info.checked,
        enabled: info.enabled !== false
      };
    }
    return live;
  }

  async function restoreTabChrome() {
    const ids = await menuIds();
    const before = await readLiveStates(ids);
    if (before.options.checked && before.tools.checked) {
      return {
        checked: true,
        restored: [],
        options_checked: true,
        tools_checked: true
      };
    }
    const restored = [];
    const after = await ps.core.executeAsModal(async context => {
      if (context?.isCancelled) throw Error('恢复选项/工具栏已取消');
      // Re-read live native state inside modal so an already-restored bar is never toggled off.
      let current = await readLiveStates(ids);
      for (const key of ['options', 'tools']) {
        if (context?.isCancelled) throw Error('恢复选项/工具栏已取消');
        if (!current[key].checked && current[key].enabled) {
          await ps.core.performMenuCommand({ commandID: current[key].command });
          current = await readLiveStates(ids);
          if (current[key].checked) restored.push(key);
        }
      }
      return current;
    }, { commandName: '恢复选项栏和工具栏', timeOut: 0 });
    return {
      checked: true,
      restored,
      options_checked: after.options.checked,
      tools_checked: after.tools.checked
    };
  }

  return { restoreTabChrome };
}

module.exports = createTabChrome;
