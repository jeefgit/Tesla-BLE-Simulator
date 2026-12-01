// Tesla BLE 仪表小程序 — 应用入口
const config = require('./config/index');

App({
  onLaunch() {
    // 全局配置挂到 app 上，页面通过 getApp().globalData 读取
    this.globalData.config = config;
    this.globalData._appCleanups = [];
  },

  // 小程序切后台：断开 BLE，避免手机持续耗电（位置由车机 BLE LocationState 主动获取，不再持续定位）
  onHide() {
    const list = this.globalData._appCleanups || [];
    for (let i = 0; i < list.length; i++) {
      try { list[i](); } catch (e) { /* 单个清理失败不影响其他 */ }
    }
  },

  // 小程序恢复前台：空实现即可
  // BleLink 有自动重连机制，位置数据随 BLE 轮询自动恢复
  onShow() {},

  // 未捕获异常 / Promise 拒绝统一打印，便于在控制台定位
  onError(err) {
    console.error('[tesla][app] 未捕获异常:', err);
  },

  onUnhandledRejection(res) {
    console.error('[tesla][app] Promise 未处理拒绝:', res && res.reason ? res.reason : res);
  },

  globalData: {
    config: null,
    _appCleanups: null,
  },
});
