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
| `vendor.openui.sensorspd` | arranca ademas `vendor.adsprpcd_sensorspd` (`adsprpcd sensorspd`); solo si el ADSP se pidio. Desde h4-2a3 el PD encuentra su registro y puede escribir en `persist/sensors` | h4-2a2 |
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

Resultado en el telefono (h4-2a2, 01-12-2026): el demonio era lo que faltaba para el «stalled
initialization», pero el PD llega entonces a su registro y aborta (`SNS_REG_INIT`): ver el apartado siguiente.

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

### Registro del PD de sensores (h4-2a3)

En h4-2a2, con el demonio, el ADSP se cayo 94 veces en 157 s (una cada 1,7 s) con
`sensor_process ... SNS_REG_INIT ... sns_registry_sensor.c:94:SNS_RC_SUCCESS == rc`. El logcat del demonio
dice por que: `apps_std_fopen_with_env failed with 0x2 for /vendor/etc/sensors/sns_reg_config`, y despues
`/../sns_reg_version (Read-only file system)` y `failed to opendir ,errno is No such file or directory`: sin
ese fichero el PD no sabe donde esta su registro. No hubo ninguna avc de `vendor_adsprpcd`.

Que entra:

- `/vendor/etc/sensors/sns_reg_config`: propio (`configs/sensors/sns_reg_config`, por `device.mk`). Son diez
  lineas clave=valor que define el firmware del ADSP, asi que no pueden diferir de las de stock: `version=1`,
  los seis nodos de `/sys/devices/soc0` con los que el PD filtra los `.json`, `file=output` (el registro, en
  `/mnt/vendor/persist/sensors/registry/registry`) y dos `property=`.
- `/vendor/etc/sensors/config/*.json`: los 37 de la MIUI (`proprietary-files.txt`, repo privado). El firmware
  lleva esa ruta fija (cadenas de `adsp.b14` y `adsp.b16`); `sns_reg_config` de stock no tiene `file=input`.
  Todos listan `TUCANA` y `365`, que es lo que da nuestro kernel en `hw_platform` y `soc_id`.
- Sin sepolicy nueva: `/vendor/etc/sensors` es `vendor_configs_file` (legible por todos los dominios),
  `/sys/devices/soc0/*` es `vendor_sysfs_soc` o `vendor_sysfs_public` (lo mismo) y `adsprpcd.te` ya da crear
  y escribir en `vendor_persist_sensors_file`. No se anade ninguna regla sin su avc.
- Sin `chown` ni `chmod` sobre `/mnt/vendor/persist/sensors`. Stock cambia el propietario de diez rutas en
  cada arranque; aqui no, porque es la particion persist del usuario y el listado de h4-2a2 no muestra que
  haga falta: `registry` es `drwxrwxr-x system system` y el demonio corre como `system:system`. Lo que hay
  dentro de `registry/` no se ha listado: es el paso 2 del guion.
- Nada arranca solo: los ficheros son datos que nadie lee sin `vendor.openui.sensorspd=1`.

Que puede escribir el PD: `registry/sns_reg_version` y los ficheros de `registry/registry/` (uno por grupo
del registro). Si la version guardada no es `1`, o si decide que los `.json` han cambiado, vuelve a volcar
los `.json` sobre el registro; los valores que los sensores calibraron despues llevan una version mayor y se
conservan (deduccion del formato, campo `ver` de cada dato; no comprobado). La copia de
`persist/sensors` del 01-12-2026 (157 entradas, en el ThinkPad) es la vuelta atras.

Guion de la prueba (con `adb root`, el cable puesto y sin dejar que el telefono duerma):

1. Los ficheros estan y con su etiqueta: `adb shell ls -lZ /vendor/etc/sensors` (`sns_reg_config`, 553 bytes,
   y `config`) y `adb shell "ls /vendor/etc/sensors/config | wc -l"` (37). Todo `vendor_configs_file`.
2. Estado de persist antes, solo nombres, propietarios y fechas (no contenidos):
   `adb shell ls -lZR /mnt/vendor/persist/sensors > persist-antes.txt`. Todo lo de `registry/` tiene que ser
   de `system`; si algo es de `root` y sin permiso para `system`, no seguir: anotarlo.
   `adb shell cat /mnt/vendor/persist/sensors/registry/sns_reg_version`: se espera `1`.
3. `adb logcat -G 16M`, para que un bucle no se coma el primer ciclo.
4. `adb shell setprop vendor.openui.audio_modules 1`, `adb shell setprop vendor.openui.sensorspd 1` y, el
   ultimo, `adb shell setprop vendor.openui.boot_adsp 1`.
5. A los 10 s: `adb shell cat /sys/bus/msm_subsys/devices/subsys0/crash_count`. Se espera `0`. Si pasa de 3
   y sigue subiendo, el bucle continua: guardar el logcat (paso 6) y `adb reboot` enseguida. No hacer
   reposo, ni quitar el cable, ni armar las `persist.*` con el ADSP en bucle.
6. Logcat del demonio por su pid (`adb shell "ps -A -o PID,ARGS | grep '[a]dsprpcd'"`, la linea que acaba en
   `sensorspd`): `adb logcat -d --pid=<pid> > sensorspd-logcat.txt`. Se espera
   `Successfully opened file /vendor/etc/sensors/sns_reg_config`, aperturas de
   `/mnt/vendor/persist/sensors/registry/...` y de `/vendor/etc/sensors/config/...`, y ningun
   `Permission denied` ni `Read-only file system`.
7. Las avc: `adb shell dmesg | grep 'avc: ' | grep adsprpcd` y
   `adb logcat -d -b all | grep 'avc: ' | grep adsprpcd`. Esperables, porque stock las permite y aqui aun no:
   lectura de `vendor_sysfs_graphics` (brillo del panel, para el sensor de luz). Cada una, con su linea,
   antes de escribir la regla.
8. Con el ADSP dos minutos arriba y `crash_count` quieto: `bash h1-explorar.sh`. Despues,
   `adb shell ls -lZR /mnt/vendor/persist/sensors > persist-despues.txt` y comparar con el de antes.
9. Solo si el ADSP aguanta: reiniciar y repetir con las `persist.*` armadas, y el reposo con el ADSP.

Resultado en el telefono (h4-2a3, 02-12-2026): el ADSP aguanta (`crash_count` 0 en los dos arranques, el
manual y el armado) y el PD lee su registro. Sepolicy que salio de la prueba:

- `vendor_adsprpcd`: una sola avc, 6 veces por arranque del ADSP, `{ search }` sobre el directorio
  `backlight` (`vendor_sysfs_graphics`) al pedir el `max_brightness` del panel. Regla en
  `sepolicy/vendor/adsprpcd.te`, solo `dir search`. La lectura del fichero no tiene avc todavia (el
  `search` denegado no deja llegar a el): si sale en la prueba siguiente, se anade entonces con su linea.
- `system_suspend`: 160 avc `{ read }` en el arranque armado, que son 16 fuentes de wakeup de los modulos
  de audio por 10 ficheros cada una, en `sysfs` a secas (los 14 misc `msm_*` de los decodificadores y
  `rx_swr_ctrl`/`tx_swr_ctrl` de bolero). Etiquetadas `sysfs_wakeup` en `sepolicy/vendor/genfs_contexts`.

## Pendiente

- dtbo propia desde nuestras overlays (hoy, la de stock de vendor/xiaomi/tucana);
- audio: la tarjeta de sonido depende del ADSP y del WCD937x (h4-2); el HAL sigue siendo el stub de AOSP y el
  amplificador TFA9874 y los cambios de Xiaomi del techpack son de h4-3;
- sensores (H5; de momento el demonio del PD, detras de `vendor.openui.sensorspd`, y su registro,
  `/vendor/etc/sensors/sns_reg_config` y `config/*.json`: faltan `sensors.qti`, el HAL y `/data/vendor/sensors`), modem y Wi-Fi como modulo (H6, paso 28), Bluetooth (H8), huella (H9) y camara (H10);
- HAL de salud propio (hoy, el de ejemplo de AOSP: DV21) y video OMX (`TARGET_DISABLE_OMX_VIDEO`);
- enlaces `/firmware`, `/dsp` y `/bt_firmware` de la raiz, solo si un blob los pide (`BOARD_ROOT_EXTRA_SYMLINKS`);
- `PRODUCT_ADB_KEYS` y el super si hiciera falta (DV15).
