// Tesla BLE 仪表小程序 — 应用入口
const config = require('./config/index');

App({
  onLaunch() {
    // 全局配置挂到 app 上，页面通过 getApp().globalData 读取
    this.globalData.config = config;
  },

  // 未捕获异常 / Promise 拒绝统一打印，便于在控制台定位
  onError(err) {
    console.error('[tesla][app] 未捕获异常:', err);
  },

  onUnhandledRejection(res) {
    console.error('[tesla][app] Promise 未处理拒绝:', res && res.reason ? res.reason : res);
  },

  globalData: {
    config: null,
  },
});
