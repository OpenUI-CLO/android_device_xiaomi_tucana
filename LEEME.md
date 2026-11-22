# device/xiaomi/tucana

Producto `openui_tucana` (V4 de docs/vendor-android16.md): `lunch openui_tucana-bp2a-userdebug`.
El kernel lo compila `device/xiaomi/tucana-kernel` dentro de `m` (DV16).

Pendiente:
- dtbo y `BOARD_INCLUDE_RECOVERY_DTBO` (la dtbo de T2 es la de stock; falta generarla o copiarla);
- sepolicy (`device/qcom/sepolicy` y `sepolicy_vndr`, V11) y matriz de framework de QTI;
- base.mk mete `health@2.0-service` y `thermal@2.0`: DV21 y DV24 los cambian (V9);
- `PRODUCT_ADB_KEYS`, `PRODUCT_SOONG_NAMESPACES` y el super si B1 lo pide (DV15).
