# device/xiaomi/tucana

Producto `openui_tucana` (V4 de docs/vendor-android16.md): `lunch openui_tucana-bp2a-userdebug`.
El kernel lo compila `device/xiaomi/tucana-kernel` dentro de `m` (DV16).

## Interruptores (H4)

Propiedades que lee `rootdir/etc/init.target.rc`. Sin ninguna, no se carga ningun modulo del kernel, el ADSP
y el CDSP no arrancan y no corre ningun demonio de FastRPC. Hacen falta `adb root` para ponerlas.

| Propiedad | Que hace con `1` | Desde |
|---|---|---|
| `persist.vendor.openui.boot_cdsp` | arranca el CDSP (`/sys/kernel/boot_cdsp/boot`) | h4-1b |
| `vendor.openui.audio_modules` | `modprobe` de `/vendor/lib/modules/modules.load` (26 modulos de audio) | h4-2a |
| `vendor.openui.boot_adsp` | arranca el ADSP y los dos `adsprpcd`; espera a que los modulos esten cargados | h4-2a |
| `vendor.openui.sensorspd` | arranca ademas `vendor.adsprpcd_sensorspd` (`adsprpcd sensorspd`); solo si el ADSP se pidio | h4-2a2 |
| `persist.vendor.openui.audio_modules` | un arranque armado pone `vendor.openui.audio_modules` | h4-2a |
| `persist.vendor.openui.boot_adsp` | un arranque armado pone `vendor.openui.boot_adsp` | h4-2a |
| `persist.vendor.openui.sensorspd` | un arranque armado pone `vendor.openui.sensorspd` | h4-2a2 |
| `persist.vendor.openui.armed` | arma el siguiente arranque, y solo ese | h4-2a |
| `persist.vendor.openui.cdsprpcd` | arranca `cdsprpcd` (el CDSP, con `boot_cdsp`) | h4-2a |

- Las `vendor.openui.*` duran hasta el siguiente reinicio: reiniciar es la vuelta atras. Las `persist.*` se
  quitan con `setprop <propiedad> 0` y un reinicio; se leen en post-fs-data.
- `persist.vendor.openui.audio_modules`, `persist.vendor.openui.boot_adsp` y `persist.vendor.openui.sensorspd`
  son de un solo uso: no hacen nada
  sin `persist.vendor.openui.armed=1`, y el arranque armado lo primero que hace (early-boot) es volver a
  escribir `armed=0` en /data, antes de cargar nada. Si ese arranque acaba en panic (un oops al cargar un
  modulo, un reinicio fallido del ADSP), el siguiente es como h4-1b: no hay bucle ni hace falta fastboot.
  Para repetir: `setprop persist.vendor.openui.armed 1` y reiniciar. `vendor.openui.armed=1` dice que este
  arranque uso su armado. Ponerlas desde la shell no hace nada hasta el reinicio. En modo cargador no se
  aplica ni se gasta el armado.
- `persist.vendor.openui.boot_cdsp` y `persist.vendor.openui.cdsprpcd` no son de un solo uso: valen en cada
  arranque hasta que se ponen a 0.
- `vendor.openui.audio_modules_loaded` la pone init despues del `modprobe`. Significa que se intento, no que
  todos los modulos cargaran (init no corta la accion si `modprobe` falla): lo cargado se mira en
  `/proc/modules`.
- Cargar los modulos no arranca el ADSP. No hay interruptor para descargar ni para apagar un DSP: en h4-1,
  `echo 0 > /sys/kernel/boot_cdsp/boot` hizo caer el CDSP.
- `boot.img` y `vendor.img` tienen que salir del mismo build: los modulos van firmados con la clave de ese
  kernel.

### Demonio del PD de sensores (h4-2a2)

En h4-2a el ADSP de la MIUI se caia 40 s despues de cada arranque (`sensor_process`, «USER-PD DOG detects
stalled initialization»): su PD de sensores sube, pero no termina de iniciarse. `vendor.openui.sensorspd=1`
sirve para comprobar si lo que le falta es su demonio de Android, que en stock es `class core`.

- Es el mismo `/vendor/bin/adsprpcd` con el argumento `sensorspd` (usuario y grupo `system`, como en stock) y
  el mismo dominio `vendor_adsprpcd`. No se anade ningun blob ni sepolicy.
- Solo arranca si ademas estan `vendor.openui.boot_adsp=1` y los modulos cargados, y lo hace antes de que se
  escriba `boot_adsp`: el vigilante cuenta desde que el ADSP sale de reset y asi el demonio ya esta
  reintentando, como en stock. Para eso hay que ponerlo ANTES que `vendor.openui.boot_adsp`. Puesto despues,
  arranca en ese momento y sirve, como tarde, desde la siguiente recarga del ADSP.
- Sin el interruptor, todo sigue como en h4-2a. No hay interruptor para pararlo: reiniciar.
- A traves del demonio el PD lee y ESCRIBE su registro en `/mnt/vendor/persist/sensors` (calibraciones; es lo
  que hace tambien bajo la MIUI). Es la primera vez que algo nuestro puede escribir ahi.
- Rutas que nombra el firmware del ADSP (cadenas de `adsp.b14`-`b16`) y que pasan por el demonio:
  `/vendor/etc/sensors/sns_reg_config` y `/vendor/etc/sensors/config` (los 37 `.json` de stock), que NO
  llevamos; `/mnt/vendor/persist/sensors/registry/...`, `sensors_list.txt` y `prox_gain.txt`, que estan en la
  particion persist del telefono; `/sys/devices/soc0/hw_platform`; y, de Xiaomi,
  `/sys/class/backlight/panel0-backlight/{brightness,max_brightness}` y
  `/sys/class/drm/card0-DSI-1/panel_info` (la politica de stock da a `vendor_adsprpcd` acceso a
  `vendor_sysfs_graphics`; la nuestra no). Si el demonio solo no basta, lo siguiente es `sns_reg_config` y
  los `.json`, y la regla de sepolicy cuando salga su avc.

Guion de la prueba (con `adb root`; el orden de los `setprop` importa):

1. `adb shell setprop vendor.openui.audio_modules 1`
2. `adb shell setprop vendor.openui.sensorspd 1`, ANTES que el del ADSP.
3. `adb shell setprop vendor.openui.boot_adsp 1`
4. Enseguida, antes de que el bufer de logcat ruede, el logcat del demonio a un fichero, por su pid completo:
   `adb shell "ps -A -o PID,ARGS | grep '[a]dsprpcd'"` (con `[a]`, grep no se lista a si mismo; el pid es el
   de la linea que acaba en `sensorspd`) y `adb logcat -d --pid=<pid> > sensorspd-logcat.txt`.
5. Que init ha corrido la accion: en `adb shell dmesg | grep 'processing action (vendor.openui'`. init la
   imprime con las propiedades ordenadas por nombre, no en el orden del rc:
   `processing action (vendor.openui.audio_modules_loaded=1 && vendor.openui.boot_adsp=1 && vendor.openui.sensorspd=1)`,
   y la del demonio sale antes que la del ADSP, que es
   `(vendor.openui.audio_modules_loaded=1 && vendor.openui.boot_adsp=1)`. Despues,
   `starting service 'vendor.adsprpcd_sensorspd'`.
6. Con el ADSP mas de un minuto arriba, `bash h1-explorar.sh`: sin caida a los 40 s, el demonio era lo que
   faltaba.
7. OBLIGATORIO antes de dar la prueba por fallida: mirar las avc de `adsprpcd`, en
   `adb shell dmesg | grep 'avc: ' | grep adsprpcd` y en `adb logcat -d -b all | grep 'avc: ' | grep adsprpcd`
   (h1-explorar.sh tambien las cuenta por dominio). Si hay alguna, lo que falla puede ser la sepolicy y no el
   demonio: «el demonio solo no basta» no se puede concluir hasta permitirlas y repetir.

## Pendiente

- dtbo propia desde nuestras overlays (hoy, la de stock de vendor/xiaomi/tucana);
- audio: la tarjeta de sonido depende del ADSP y del WCD937x (h4-2); el HAL sigue siendo el stub de AOSP y el
  amplificador TFA9874 y los cambios de Xiaomi del techpack son de h4-3;
- sensores (H5; de momento solo el demonio del PD, detras de `vendor.openui.sensorspd`: faltan
  `/vendor/etc/sensors`, `sensors.qti` y el HAL), modem y Wi-Fi como modulo (H6, paso 28), Bluetooth (H8), huella (H9) y camara (H10);
- HAL de salud propio (hoy, el de ejemplo de AOSP: DV21) y video OMX (`TARGET_DISABLE_OMX_VIDEO`);
- enlaces `/firmware`, `/dsp` y `/bt_firmware` de la raiz, solo si un blob los pide (`BOARD_ROOT_EXTRA_SYMLINKS`);
- `PRODUCT_ADB_KEYS` y el super si hiciera falta (DV15).
