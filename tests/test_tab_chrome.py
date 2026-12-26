import asyncio
from types import SimpleNamespace
from unittest import IsolatedAsyncioTestCase
from unittest.mock import AsyncMock, Mock

from backend.main import Application, UxpBridge


class TabChromeTests(IsolatedAsyncioTestCase):
    def setUp(self):
        self.bridge=Mock(spec=UxpBridge)
        self.bridge.busy=False
        self.bridge._queue=[]
        self.bridge.restore_tab_chrome=AsyncMock(return_value={
            'checked':True,'options_checked':True,'tools_checked':True,'restored':['tools']})
        self.app=SimpleNamespace(
            bridge=self.bridge, closing=False, updating=False,
            stability=SimpleNamespace(active=False), photoshop_launcher=SimpleNamespace(active=False),
            preferences=SimpleNamespace(data={'shortcuts':{'toggle':'tab'}}),
            desktop=SimpleNamespace(gui=SimpleNamespace(GetForegroundWindow=lambda:1),_is_photoshop=lambda hwnd:hwnd==1),
            operation_lock=asyncio.Lock())
        self.app.restore_tab_chrome=Application.restore_tab_chrome.__get__(self.app)

    async def test_busy_before_dispatch_waits_and_coalesces(self):
        self.bridge.busy=True
        Application.schedule_restore_tab_chrome(self.app,delay=0)
        await asyncio.sleep(.01)
        self.bridge.restore_tab_chrome.assert_not_called()
        Application.schedule_restore_tab_chrome(self.app,delay=0)
        self.bridge.busy=False
        await self.app._tab_chrome_task
        self.bridge.restore_tab_chrome.assert_awaited_once()

    async def test_long_task_and_focus_loss(self):
        self.bridge.busy=True
        Application.schedule_restore_tab_chrome(self.app,delay=0)
        await asyncio.sleep(1.6)
        self.bridge.busy=False
        await self.app._tab_chrome_task
        self.bridge.restore_tab_chrome.assert_awaited_once()
        self.bridge.busy=True
        Application.schedule_restore_tab_chrome(self.app,delay=0)
        await asyncio.sleep(.02)
        self.app.desktop.gui.GetForegroundWindow=lambda:2
        self.bridge.busy=False
        await self.app._tab_chrome_task
        self.bridge.restore_tab_chrome.assert_awaited_once()

    async def test_no_republish_or_cancel_after_dispatch(self):
        entered,release=asyncio.Event(),asyncio.Event()
        async def pending():
            entered.set()
            await release.wait()
            raise TimeoutError()
        self.bridge.restore_tab_chrome.side_effect=pending
        Application.schedule_restore_tab_chrome(self.app,delay=0)
        task=self.app._tab_chrome_task
        await asyncio.wait_for(entered.wait(),1)
        Application.schedule_restore_tab_chrome(self.app,delay=0)
        self.assertIs(task,self.app._tab_chrome_task)
        release.set()
        await task
        self.bridge.restore_tab_chrome.assert_awaited_once()

    async def test_recheck_foreground_and_final_state(self):
        self.app.desktop.gui.GetForegroundWindow=lambda:2
        self.assertEqual((await self.app.restore_tab_chrome(manual=False))['skipped'],'outside')
        self.bridge.restore_tab_chrome.assert_not_called()
        self.bridge.restore_tab_chrome.return_value['tools_checked']=False
        with self.assertRaisesRegex(RuntimeError,'工具'):
            await self.app.restore_tab_chrome()
