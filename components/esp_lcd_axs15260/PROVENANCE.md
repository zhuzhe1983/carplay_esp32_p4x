# AXS15260 驱动来源

复制自 [Ergou-/esp32-p4-c5-aibox](https://gitee.com/Ergou-/esp32-p4-c5-aibox/tree/mipi_lcd/components/esp_lcd_axs15260)，`mipi_lcd` 分支提交 `4dc245529e592cb3bb1ff64cea3841a7e1f0503e`。源文件声明 Apache-2.0，已保留文件内声明及原有初始化表。

本地修改：使用拆分后的 ESP-IDF 驱动组件依赖；触摸配置新增可选 `bus_handle`，与 AXP2101 共用板级 I2C 总线，释放时仅删除自己创建的总线。LCD 与触摸共用 GPIO26，板级代码传入 `rst_gpio=GPIO_NUM_NC`，禁止触摸在显示初始化后复位 LCD。触摸数据仅由 GPIO27 下降沿触发读取。

DSI PHY 时钟源设为 `0`，交由 ESP-IDF v5.5.3 的 `esp_lcd_new_dsi_bus()` 根据芯片修订选择默认值。原宏 `MIPI_DSI_PHY_CLK_SRC_DEFAULT` 在该 SDK 中仍指向旧版 PLL_F20M，在 P4 v3.x 的 HAL 中会触发 `abort()`；实际 v3.2 启动日志和 ELF 地址解析已定位到此分支。像素时钟使用独立的 `MIPI_DSI_DPI_CLK_SRC_DEFAULT`，不使用该旧 PHY 别名。
