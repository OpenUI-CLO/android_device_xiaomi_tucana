# device/xiaomi/tucana

Producto `openui_tucana` (V4 de docs/vendor-android16.md): `lunch openui_tucana-bp2a-userdebug`.
El kernel lo compila `device/xiaomi/tucana-kernel` dentro de `m` (DV16).

## Interruptores (H4)

Propiedades que lee `rootdir/etc/init.target.rc`. Hace falta `adb root` para ponerlas.

Desde h4-2b el audio del kernel se enciende solo en cada arranque normal: los 27 modulos (26 hasta h4-3a), el ADSP, los tres
`adsprpcd` y la tarjeta `sm6150-idp-snd-card` (en h4-2a3, a los 14,6 s). El CDSP sigue apagado salvo que se pida.

| Propiedad | Que hace | Desde |
|---|---|---|
| `persist.vendor.openui.audio_off` | con `1`, el arranque NO enciende el audio (apagado manual) | h4-2b |
| `persist.vendor.openui.audio_pending` | el freno contra bucles de arranque. La escribe init; el usuario solo la pone a `0` para rearmar | h4-2b |
| `vendor.openui.audio_gate` | lo que leyo este arranque: `pending` y `audio_off`, en ese orden. `00` = audio encendido. Solo informa | h4-2b |
| `vendor.openui.audio_skipped` | `1`: este arranque se salto el audio por el freno; `2`: por `audio_off`. Solo informa | h4-2b |
| `vendor.openui.audio_modules` | con `1`, `modprobe` de `/vendor/lib/modules/modules.load` (27 modulos de audio) | h4-2a |
| `vendor.openui.boot_adsp` | con `1`, arranca el ADSP y los dos `adsprpcd`; espera a que los modulos esten cargados | h4-2a |
| `vendor.openui.sensorspd` | con `1`, arranca ademas `vendor.adsprpcd_sensorspd` (`adsprpcd sensorspd`); solo si el ADSP se pidio. El PD lee y escribe su registro en `persist/sensors` | h4-2a2 |
| `persist.vendor.openui.audio_hal_stub` | con `1`, el servicio de audio carga el HAL stub (`audio.primary.default`, sin sonido) en vez del real. Reiniciar | h4-3b |
| `persist.vendor.openui.spk_guard_db` | atenuacion fija del HAL real, en dB (0..60). Sin poner o fuera de rango: 24. La lee al abrirse: reiniciar. **No se baja de 24 sin proteccion de altavoz** (ver "Nivel") | h4-3b |
| `persist.vendor.openui.audio_acdb` | con `1`, el HAL real abre `libacdbloader.so` y calibra el ADSP con los `.acdb` de MIUI. Sin poner: sin ACDB, como h4-3b2. **Solo cuenta tras reiniciar el telefono** (`adb reboot`), para ponerla y para quitarla: init la copia a la de abajo una vez por arranque | h4-3c |
| `ro.vendor.openui.audio_acdb_boot` | la copia de la anterior que init escribe en `early-boot` (`0` si no estaba puesta). Es la que lee el HAL: la ACDB se decide una vez por arranque. Solo informa; no se puede cambiar hasta reiniciar | h4-3c |
| `persist.vendor.openui.audio_acdb_cut` | con la ACDB pedida, que tipos de calibracion del `.acdb` pasan al kernel: `full` (todos; sin poner), `nothing`, `no_afe`, `no_adm`, `no_asm`, `no_custom`, `only_afe`, `only_adm` (ver h4-3c2). **Solo cuenta tras reiniciar el telefono**: init la copia a la de abajo | h4-3c2 |
| `ro.vendor.openui.audio_acdb_cut_boot` | la copia de la anterior que init escribe en `early-boot` (`full` si no estaba puesta). El HAL se la da al kernel (control `OpenUI ACDB Cut`) antes de abrir el loader. Solo informa | h4-3c2 |
| `persist.vendor.openui.spk_guard_acdb_db` | atenuacion minima del HAL con ACDB activa, en dB (24..60). Sin poner, fuera de rango o por debajo de 24: 60 (ganancia 32/32768), el nivel de la primera prueba con ACDB. Bajar a 48 y a 36 es un `setprop` explicito y reiniciar. El HAL aplica el mayor de esta y `spk_guard_db`. **No se baja de 36 sin validarlo de oido** (ver h4-3c) | h4-3c |
| `persist.vendor.openui.boot_cdsp` | con `1`, arranca el CDSP (`/sys/kernel/boot_cdsp/boot`) | h4-1b |
| `persist.vendor.openui.cdsprpcd` | con `1`, arranca `cdsprpcd` (el CDSP, con `boot_cdsp`) | h4-2a |

### Encendido por defecto y freno (h4-2b)

- En early-boot init calcula la puerta: `vendor.openui.audio_gate` = `audio_pending` seguido de `audio_off`,
  cada una como `0` si no existe. Con `00` pone `vendor.openui.sensorspd`, `vendor.openui.audio_modules` y
  `vendor.openui.boot_adsp` a `1`, en ese orden: el mismo camino del arranque armado probado en h4-2a3 (los
  modulos se cargan despues de las acciones de `boot`, con `pd-mapper` ya en marcha), nunca antes que alli y
  una pasada de la cola de init mas tarde (alli los ponia la propia accion de early-boot). Los tiempos de
  h4-2a3 (carga a los 12,3 s, tarjeta a los 14,6 s) hay que volver a medirlos.
- **Freno.** `panic_on_oops` vale 1 y el kernel reinicia a los 5 s de un panico: un oops en un probe de audio en
  cada arranque seria un bucle. Antes de encender nada, init escribe `persist.vendor.openui.audio_pending=1`
  (el `setprop` no vuelve hasta que init ha escrito el fichero de /data y ha hecho fsync de el y de su
  directorio), y la devuelve a `0` cuando `sys.boot_completed=1`. Si un arranque la encuentra a `1`, el
  anterior encendio el audio y no llego a completarse: no enciende nada, deja `vendor.openui.audio_skipped=1`
  y el telefono arranca como h4-1b.
- **Que llega a disco: leido en el codigo, sin probar con un panico real.** /data es f2fs con
  `fsync_mode=nobarrier`: el fsync del fichero no manda vaciar la cache del UFS (`fs/f2fs/file.c`). Lo que
  cuenta es el fsync del directorio: f2fs hace ahi un checkpoint (`need_do_checkpoint`, `CP_NON_REGULAR`), y el
  checkpoint sale con `REQ_PREFLUSH | REQ_FUA` porque la opcion de montaje `nobarrier` no esta puesta
  (`fs/f2fs/data.c`, `META_FLUSH`). Si `pending=1` se perdiera en un panico con reinicio duro, el arranque
  siguiente volveria a encender: el bucle que el freno debe cortar. Prueba pendiente en el telefono, sin audio
  de por medio: con el arranque completado, `setprop persist.vendor.openui.audio_pending 1` y enseguida
  `echo c > /proc/sysrq-trigger`; el arranque siguiente tiene que salir saltado por el freno. Si no, quitar
  `fsync_mode=nobarrier` de /data o forzar un `sync` tras el `setprop`.
- **El freno es pegajoso.** `audio_pending` se queda a `1`, arranque tras arranque, hasta que se rearma a mano:
  `adb shell setprop persist.vendor.openui.audio_pending 0` y reiniciar. No se rearma solo: reintentar por su
  cuenta convertiria un bucle en un bucle cada dos arranques. Antes de rearmar conviene sacar el motivo del
  arranque fallido (`bash h3-reposo.sh pstore`, `h1-explorar.sh`).
- El freno salta tambien si el arranque anterior se corto por otra causa antes de `boot_completed` (apagar con
  el boton durante el arranque, bateria). Se rearma igual.
- En un arranque saltado los tres interruptores `vendor.openui.*` se pueden poner a mano, como en h4-2a
  (`sensorspd` antes que `boot_adsp`). El freno sigue puesto: si esa prueba acaba en panico, el arranque
  siguiente tambien se salta.
- **Apagado manual:** `adb shell setprop persist.vendor.openui.audio_off 1` y reiniciar. Ese arranque deja
  `vendor.openui.audio_skipped=2` y no toca `audio_pending`. Para volver: `audio_off 0` y reiniciar.
- Una puerta que no sea `00`, `10`, `11` ni `01` (un valor distinto de 0 o 1 en alguna de las dos) no enciende
  nada y no pone `audio_skipped`.
- En modo cargador early-boot no corre: no hay puerta, no se carga nada y `audio_pending` no se toca.
- El freno solo cubre el arranque. Un panico despues de `boot_completed` es un reinicio normal, y el siguiente
  arranque vuelve a encender el audio. Se rearma en `boot_completed`, no cuando el audio ha demostrado ser
  estable: el unico fallo del ADSP visto en este telefono llegaba 40 s despues de salir de reset (h4-2a), que
  puede ser despues de `boot_completed`. Aquel era una recarga del subsistema, no un panico; uno asi que
  acabara en panico seria un bucle con el freno rearmado en cada vuelta (adb responde unos segundos cada vez:
  `audio_off 1`). `h1-explorar.sh` anota a que uptime llegan la puerta, el rearme y el reset del ADSP; si el
  rearme llega antes de reset + 40 s, valorar retrasarlo.
- Si el ADSP entra en bucle de caidas (no es un panico: se recarga solo), reiniciar no lo arregla, porque el
  arranque siguiente lo vuelve a encender: primero `audio_off 1`, despues reiniciar.
- `persist.vendor.openui.armed`, `persist.vendor.openui.audio_modules`, `persist.vendor.openui.boot_adsp` y
  `persist.vendor.openui.sensorspd` (h4-2a) ya no existen para init. Si siguen a `1` en el telefono, no hacen
  nada.
- **Vuelta atras:** `audio_off=1` y reiniciar; o flashear el `vendor.img` de h4-2a3 (con su `boot.img`: los
  modulos van firmados con la clave de ese kernel), donde nada se enciende sin pedirlo.

### Lo demas

- Los guiones de h4-2a2 y h4-2a3 de mas abajo ponen los interruptores a mano. En h4-2b eso solo tiene sentido
  en un arranque saltado (`audio_off=1`); lo que dicen del arranque armado y de sus `persist.*` es historia.
- Las `vendor.openui.*` duran hasta el siguiente reinicio. Las `persist.*` se cambian con `setprop` y valen
  desde el reinicio siguiente; se leen en post-fs-data.
- `persist.vendor.openui.boot_cdsp` y `persist.vendor.openui.cdsprpcd` valen en cada arranque hasta que se
  ponen a 0.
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
  `sepolicy/vendor/adsprpcd.te`: `dir search` (h4-2a3) y `file r_file_perms` (h4-2c, tras salir la avc de `read` en h4-2b). Antes de h4-2b la lectura del fichero no tenia avc (el
  `search` denegado no deja llegar a el): si sale en la prueba siguiente, se anade entonces con su linea.
- `system_suspend`: 160 avc `{ read }` en el arranque armado, que son 16 fuentes de wakeup de los modulos
  de audio por 10 ficheros cada una, en `sysfs` a secas (los 14 misc `msm_*` de los decodificadores y
  `rx_swr_ctrl`/`tx_swr_ctrl` de bolero). Etiquetadas `sysfs_wakeup` en `sepolicy/vendor/genfs_contexts`.

### Amplificador del altavoz (h4-3a)

Que el altavoz PUEDA sonar con `tinymix` y `tinyplay`, sin HAL. Lo que sigue esta leido en el codigo;
**sin probar en el telefono**.

- El altavoz cuelga de un NXP TFA9874 (i2c-2, 0x34; reset TLMM 12, irq TLMM 56) que recibe las muestras por
  PRI_MI2S_RX. Driver: el GPL del arbol (`sound/soc/codecs/tfa98xx`, v6.6.3), como modulo
  `snd-soc-tfa98xx.ko` (`snd_soc_tfa98xx` en `/proc/modules`). Es el modulo 27 de `modules.load`, justo antes
  de `machine_dlkm.ko`, y ese orden hay que mantenerlo.
- `machine_dlkm` da a PRI_MI2S_RX el codec `tfa98xx.2-0034` (dai `tfa98xx-aif-2-34`) solo si el dispositivo
  I2C del nodo `nxp,tfa98xx` tiene driver enlazado cuando monta la tarjeta. Si no (modulo sin cargar, probe
  fallido), se queda el codec stub de antes y la tarjeta se registra igual. Una linea de dmesg lo dice, detras
  de «Sound card ... registered»: `PRI_MI2S_RX codec: tfa98xx.2-0034, dai tfa98xx-aif-2-34`, o
  `PRI_MI2S_RX codec: stub (motivo): the speaker will not sound`. PRI_MI2S_TX y los demas enlaces no cambian.
- Firmware: `/vendor/firmware/tfa98xx.cnt` de la MIUI (510 bytes; `proprietary-files.txt`). Lo lee el kernel
  cuando la tarjeta enlaza el codec. Sin el no hay reproduccion (`Container file not loaded`) y el
  amplificador sigue apagado.
- **Sin proteccion de altavoz.** El TFA9874 no tiene DSP; en stock el algoritmo corre en el ADSP. Aqui arranca
  en bypass (`probus_ext_dsp=0`): solo se escriben los registros del .cnt, con la ganancia fija de Xiaomi y el
  boost al maximo (DCVOS=63). **No hay control de volumen** (el .cnt no trae pasos de volumen): el nivel se
  pone en las muestras. Los unicos controles del driver son `TFA Profile` y `TFA Stop`. El de calibracion
  (`TFA Calibration`, que escribe la MTP del chip) no se crea en bypass; con `probus_ext_dsp=-1` volveria: no
  tocarlo. Tampoco leer ni escribir los ficheros de `/sys/kernel/debug/tfa98xx-34` (leer `R` lanza una
  calibracion; `OTC`, `MTPEX` y `calibrate` escriben la MTP). Solo root, y dan `ENODEV` mientras el .cnt no
  este cargado; `version` y `fw-state` si se pueden leer.
- El amplificador solo esta encendido mientras hay un stream en PRI_MI2S_RX: el probe lo deja en power-down,
  la carga del .cnt no toca el chip (un amplificador sin DSP no se «precarga», como en el driver de stock), el
  primer stream escribe los registros del .cnt y lo enciende, y al cerrar el stream se apaga (PWDN=1, AMPE=0).
- Si el amplificador deja de contestar por I2C, el driver reintenta 50 veces cada acceso (como el de stock);
  los avisos `i2c error, retries left` del dmesg van con limite de ritmo. El bus es el de la bomba de carga
  (BQ25970): `h1-explorar.sh` los cuenta y mira que el BQ25970 siga con driver.
- El driver limita el front-end a S16_LE y a la frecuencia del perfil (48 kHz). Para el HAL habra que verlo
  (`pcm_sample_format`, `pcm_no_constraint`).
- Primera prueba de sonido: `pruebas/h4-altavoz.sh`, solo con permiso expreso, empezando en -40 dBFS.
  `h1-explorar.sh` (bloque `tfa`) dice antes, sin escribir nada, si el codec es el TFA o el stub.
- **Vuelta atras**, de menos a mas:
  - `persist.vendor.openui.audio_off=1` y reiniciar: sin audio del kernel, como antes de h4-2b.
  - Codec stub sin tocar imagenes: con `audio_off=1`, tras arrancar,
    `adb shell modprobe -d /vendor/lib/modules machine_dlkm tfa_force_stub=1` y despues los interruptores a
    mano (`sensorspd`, `audio_modules`, `boot_adsp`); `modprobe` no recarga un modulo ya cargado. Sin probar.
  - Codec stub en cada arranque: `machine_dlkm.tfa_force_stub=1` en `BOARD_KERNEL_CMDLINE` (el `modprobe` de
    Android lee de ahi las opciones de los modulos) y `boot.img` nuevo.
  - Sin el driver: quitar `snd-soc-tfa98xx.ko` de `BOARD_VENDOR_KERNEL_MODULES_LOAD` (`vendor.img` nuevo). El
    paquete se arma con `H1_SIN_TFA=1 bash h1-paquete.sh` (31 .ko, 26 en `modules.load`; lo deja dicho en
    `img/modulos.txt`); sin la variable, `h1-paquete.sh` lo rechaza. `h1-explorar.sh` dara entonces FALTA en
    el bloque `tfa` (nada carga el modulo): es lo esperado.
  - Sin compilarlo: `CONFIG_SND_SOC_TFA98XX` fuera de `tucana.config` y el `.ko` fuera de
    `TARGET_KERNEL_MODULES` y de `modules.load`. `h1-paquete.sh` no arma hoy un paquete h4-3 asi (espera los 31
    `.ko`): habria que ensenarselo antes.
  - No desenlazar el driver a mano (`unbind` en sysfs) ni descargar el modulo: el driver no lo aguanta (deja
    la interrupcion registrada y listas a medio liberar). Las vueltas atras son las de arriba.
  - `snd_soc_tfa98xx.probus_ext_dsp=-1` devuelve el `ext_dsp` original del driver; hoy eso deja el
    amplificador sin arrancar (no hay transporte de mensajes al ADSP). Es para cuando lo haya.
- **Despues:** la proteccion del altavoz en el ADSP y la proximidad por ultrasonidos (Elliptic/mius), que usa
  PRI_MI2S_TX y el mismo amplificador. h4-3a no quita ni cierra nada de eso: solo cambia el codec de
  PRI_MI2S_RX.

### HAL de audio real (h4-3b)

Que un sonido de Android salga por el altavoz a traves del HAL. Compilado y leido en el codigo;
**sin probar en el telefono**.

**Que hay**

- `audio.primary.sm6150`: el primary-hal de CLO (`vendor/qcom/opensource/audio-hal/primary-hal`), compilado
  contra Android 16 con tres cambios pequenos (dos de tipos y la guarda del altavoz). El servicio es el mismo
  HIDL 7.1 de antes (`vendor.audio-hal`, 32 bits): la biblioteca que cuenta es
  `/vendor/lib/hw/audio.primary.sm6150.so`. El stub `audio.primary.default` sigue instalado.
- Camino: `SND_DEVICE_OUT_SPEAKER` -> back end `PRI_MI2S_RX` (`PRI_MI2S_RX Audio Mixer MultiMediaN`) -> TFA9874.
  Back end a 48 kHz, dos canales, `S24_LE` (lo de stock, y lo que puso `pruebas/h4-altavoz.sh`); el HAL abre
  el front end a 48 kHz, estereo, 16 bits.
- La unica salida de la politica lleva solo el flag PRIMARY. Para ella el HAL de CLO usaria el caso de baja
  latencia (pcm 13, `MultiMedia5`), un front end que nunca se ha abierto en este telefono. Con
  `vendor.audio.feature.deepbuffer_as_primary.enable=true` (device.mk) la salida primaria es la de deep buffer:
  pcm 0, `MultiMedia1`, `PRI_MI2S_RX Audio Mixer MultiMedia1`, lo mismo que sono en h4-3a con `tinyplay`. La
  baja latencia vuelve cuando el pcm 13 se haya probado a mano.
- `stagefright` va en las imagenes de depuracion (`PRODUCT_PACKAGES_DEBUG`): es lo unico que reproduce un fichero
  por AudioFlinger desde la shell, y `pruebas/h4-sonido-android.sh` lo necesita.
- `/vendor/etc/mixer_paths_idp.xml` y `/vendor/etc/audio_platform_info_intcodec.xml`: generados desde los de
  CLO con `configs/audio/tools/gen_audio_xml.py` (lee tambien dos ficheros de la MIUI: el camino del auricular
  y los de ultrasonidos). Cada linea que cambia lleva una nota `tucana`. `tools/check_mixer_controls.py` busca
  los controles de las lineas activas en las fuentes del kernel: 271 de 271 (es una busqueda de cadenas, no
  el telefono).
- Politica: `primary_audio_policy_configuration.xml` propio, con **solo el altavoz** y una salida PCM mezclada.
  El resto (`audio_policy_configuration.xml`, r_submix, tablas de volumen) es lo generico de AOSP de antes.
- Sin ACDB (`libacdbloader.so` no esta: el HAL lo dice en el log y sigue), sin proteccion de altavoz del HAL
  (`vendor.audio.feature.spkr_prot.enable=false`), sin la extension TFA de CLO, sin WSA.

**Que NO hay todavia** (y falla limpio: la politica no lo pide)

- Auricular, cascos, USB, Bluetooth y microfonos: no estan en la politica. Sus caminos si estan en
  `mixer_paths_idp.xml` (los de CLO; el auricular, como en stock, por `EAR` del wcd937x), sin probar.
- Offload comprimido, MMAP y salida directa: fuera de la politica, y el HAL los rechaza mientras la guarda
  este puesta. Sus rutas hacia `PRI_MI2S_RX` estan comentadas en el XML.
- Voz, FM y loopback hacia el altavoz (`PRI_MI2S_RX_Voice Mixer`, `Port Mixer`, `DL_HL`): comentadas. Una
  llamada en manos libres no sonaria. Vuelven con la proteccion (h4-3f).
- Ultrasonidos: los controles y caminos de stock estan en el XML como comentarios `tucana, ultrasound`
  (nuestro kernel no tiene los drivers Elliptic/MIUS y el HAL de CLO no los usa). `PRI_MI2S_TX` no se toca.
  No borrarlos.
- Referencia de eco: los caminos `echo-reference` apuntan a `WSA_CDC_DMA_RX_0`, como en CLO y en el XML base
  de stock. Sin microfonos no se usan; se revisa con ellos.

**Nivel: de donde sale el tope**

El altavoz no tiene proteccion de excursion ni de temperatura y el amplificador no tiene volumen. Hay dos
capas, las dos puestas por defecto y ninguna depende del volumen de Android:

1. Kernel (`snd_soc_tfa98xx.ampgain_cap`, por defecto 11): baja la ganancia analogica del TFA y apaga el
   boost. Segun su propia nota son unos -24,7 dB frente al .cnt (0,58 V de pico a fondo de escala), pero con
   la ley de ganancia **inferida**: hasta compararlo de oido no se cuenta con esos 24 dB. Lo que no depende de
   esa ley: sin boost la salida no pasa de la tension de bateria.
2. HAL, la guarda (`hal/audio_hw.c`, `spk_guard_apply`): al entrar en `out_write()` multiplica **todas** las
   muestras PCM de **todos** los streams por una ganancia fija, antes de que nada llegue al driver. Por
   defecto 24 dB: ganancia Q15 = floor(32768 * 10^(-24/20)) = 2067, es decir 20*log10(2067/32768) =
   -24,002 dB; una muestra a fondo de escala (32767) sale como 2066 (-24,006 dBFS). El redondeo es hacia
   cero. Va despues del volumen, de las curvas y de los efectos de Android (todo eso ocurre en audioserver,
   antes de `out_write`), asi que con el volumen al maximo, o con un efecto que amplifique, lo que llega al
   amplificador no pasa de -24 dBFS de pico. Lo que no pasa por `out_write` (offload, MMAP) se rechaza al
   abrir; un formato que no se sabe escalar se sustituye por silencio.

   Lo que el HAL aplica lo dice en cuatro sitios (h4-3b2; en la primera prueba de h4-3b no se pudo ver en
   ninguno de los dos que habia):
   - en el logcat cada vez que una salida sale de reposo, junto a cada reproduccion: `audio_hw_primary:
     speaker guard: stream start: 24 dB (gain 2067/32768), samples attenuated: usecase(0:
     deep-buffer-playback) format(0x1)`. En vez de `samples attenuated` puede decir `format cannot be scaled,
     silenced` o, con la guarda a 0 dB, `not attenuated`. **Es la prueba que vale**;
   - en el volcado de cada salida, que no se pierde cuando el logcat da la vuelta: `dumpsys
     media.audio_flinger | grep "OpenUI speaker guard"` (sale bajo `Hal stream dump:`);
   - en el volcado del dispositivo, que AudioFlinger solo pide con `--hal` o `--all`: `dumpsys
     media.audio_flinger --hal | grep "OpenUI speaker guard"` (por eso no salio el 04-12);
   - en el logcat al abrirse (`spk_guard_init: speaker guard: every PCM stream attenuated by 24 dB (gain
     2067/32768)`), a los 15 s del arranque: cuando alguien mira, el bufer `main` ya ha rodado. No cuenta.

   El volumen de Android va **antes** de la guarda y tambien resta: con el volumen de musica en 3 de 15 son
   -40 dB y en 8 de 15, -21 dB (columna `G db` de la pista en `dumpsys media.audio_flinger`). El tono de
   -40 dBFS con volumen 3 llega a la guarda con pico 3 sobre 32767 y sale en 0: silencio digital. Con volumen
   8 sale con pico 1. Asi "funciona y no se oye" es lo esperado (04-12); `h4-sonido-android.sh` hace esa
   cuenta antes de sonar y en el resultado.

Las dos capas se suman: si la del kernel da lo que dice, el total son unos -48,7 dB respecto a stock (unos
37 mV de pico). La primera prueba sonara MUY bajo, o no se oira: es lo esperado.

**La guarda del HAL no se baja de 24 dB** mientras no haya proteccion de altavoz. Es la unica capa con numero
cierto: con `spk_guard_db` en 12, por ejemplo, el requisito (-24 dBFS como mucho al amplificador con el volumen
al maximo) pasaria a depender de la ley inferida del kernel. Solo se podra bajar cuando el tope del kernel
este comprobado de oido (abajo, "Orden de la primera prueba") **y** la suma comprobada de las dos capas siga
en 24 dB o mas. Para oir las pruebas no se toca la guarda: se sube el nivel del fichero
(`pruebas/h4-sonido-android.sh` admite -18, -12, -6 y 0 dBFS, solo con la guarda vista en ese arranque; con
0 dBFS llegan -24 dBFS al amplificador, el limite). `0` quita la guarda del HAL y vuelve a aceptar offload y
MMAP: solo con la proteccion del ADSP en marcha. `pruebas/h4-sonido-android.sh` se niega a sonar con la guarda
por debajo de 24 dB o con `ampgain_cap` por encima de 11.

**h5b (08-12-2026): tope diario 22.** Lo de arriba es la historia de h4-3b a h4-4v1. Desde h5b:
- `configs/modules.options` (instalado como `/vendor/lib/modules/modules.options` por
  `BOARD_VENDOR_KERNEL_MODULES_OPTIONS_FILE`) carga snd-soc-tfa98xx con `ampgain_cap=22`: +6 dB sobre el 11,
  sin boost. La ley medida es 20*log10(N/11) +-0,2 dB; con 22 y un seno a fondo de escala no hay recorte
  electrico y el altavoz comprime 0,5 dB (docs/volumen-altavoz.md del proyecto). El defecto del driver sigue
  en 11: quitar esa linea es la vuelta atras.
- Un `snd_soc_tfa98xx.ampgain_cap=N` en la cmdline (imagenes de prueba) sigue mandando: libmodprobe lo anade
  detras del de modules.options y el kernel se queda con el ultimo valor.
- El HAL (v1c, `SPK_GUARD_CAP_MAX` 22) da la guarda pedida (0 dB por defecto sin ACDB) con el tope leido en 22
  o menos; sin leer o por encima de 22, el mismo fallo seguro de antes (60 con ACDB, 24 como minimo sin ella).
- La voz en manos libres no pasa por la guarda: con el tope 22 tambien sube 6 dB. Aceptado sin probar (no hay
  llamadas en las pruebas).

Lo que no pasa por la guarda: un cliente ALSA directo con root (`tinyplay`, `pruebas/h4-altavoz.sh`). Ahi solo
acotan el nivel del fichero (-24 dBFS como mucho en el guion) y el tope del kernel.
La guarda atenua tambien lo que vaya a otros dispositivos (cuando los haya): es a proposito, la ruta de un
stream puede cambiar por debajo.

Las curvas de volumen son las de AOSP, sin tocar: una curva recortada se sumaria a lo anterior y no protege
(un efecto la salta).

**Sin tarjeta**

- Si el arranque no enciende el audio (freno puesto o `audio_off=1`), init pone
  `ro.hardware.audio.primary=default` en early-boot y el servicio carga el stub: como en h4-3a.
- Si el audio se enciende pero la tarjeta no llega a registrarse, el HAL real la espera 40 s (40 intentos de
  1 s) y devuelve error: audioserver se queda sin modulo primario (sin sonido, sin bucle de reinicios; leido
  en el codigo). Ese arranque no tiene ni el stub. Mientras dura la espera `boot_completed` se retrasa (en la
  T1, unos 60 s) y `audio_pending` sigue a 1: un reinicio a mano en ese minuto dispara el freno (el arranque
  siguiente sale sin audio; se rearma con `setprop persist.vendor.openui.audio_pending 0`).
- Con un valor que no sea `0` ni `1` en `audio_pending` o en `audio_off` ninguna puerta casa y ninguna de las
  tres acciones del stub tampoco: no hay audio del kernel y el servicio carga el HAL real, que espera la
  tarjeta 40 s y se queda sin modulo primario. No es un bucle; se arregla poniendo la propiedad a `0` o `1`.
- Con dos de los tres interruptores del stub a `1`, el segundo `setprop` de `ro.hardware.audio.primary` falla
  (es de solo lectura y ya vale `default`) y deja una linea de error de init en el log: inocua.
- Si el HAL real se cae (en `adev_open` o en el primer `out_write`), init relanza `vendor.audio-hal` y
  `audioserver` en bucle. No reinicia el telefono; se sale con `audio_hal_stub=1`. `pruebas/h1-explorar.sh`
  dice cuantas veces ha arrancado audioserver.

**Lo nuevo que hace el HAL al arrancar** (y nunca se ha hecho en este telefono)

- `audio_route_init` **lee todos los controles** de la tarjeta (h4-3a evito a proposito el volcado de
  `tinymix`) y escribe los valores por defecto del XML que difieran. Con `panic_on_oops=1` un fallo en un
  `get` de un control es un reinicio. El freno lo cubre si ocurre antes de `boot_completed` (el arranque
  siguiente sale sin audio y con el stub); si ocurre despues, el telefono reinicia en bucle con adb accesible
  unos segundos cada vez: `audio_hal_stub=1`.
- El margen del freno es justo y no esta medido con el HAL real: la tarjeta sale a los 14,0-14,6 s, el HAL
  (que arranca hacia los 12,5 s y reintenta cada segundo) leeria los controles hacia los 14,6-15,6 s, y el
  freno se rearma con `boot_completed` a los 17,5-18,1 s. El primer sonido (primer `pcm_open` del HAL) llega
  siempre despues, fuera del freno.
- Por eso la prueba va por pasos, con el stub primero: "Orden de la primera prueba".

**Orden de la primera prueba** (no saltarse pasos)

La imagen con el HAL real **suena sola desde el primer arranque**: sonido de carga al enchufar el USB, bloqueo,
toques. No existe un "primer arranque sin sonido" si no se pide antes. Y el tope del kernel no lo ha oido
nadie: su ley y hasta su sentido son inferidos (no hay hoja de datos del TFA9874). Si `AMPGAIN=11` no atenuase,
queda la guarda del HAL (0,63 V de pico: inocuo). Si el sentido fuese el contrario (improbable, no descartado),
11 seria ganancia, las dos capas se anularian y solo quedaria el techo de la tension de bateria, hasta 2,4 W
con la senal recortada. Asi que el tope se comprueba **antes** de dejar sonar a Android:

1. **Antes de flashear h4-3b**, con la ROM de h4-3a arrancada: `adb root` y
   `adb shell setprop persist.vendor.openui.audio_hal_stub 1`; `getprop` tiene que devolver `1`. Es `persist`:
   se conserva al actualizar sin formatear `/data`. Si hubiera que formatear, este paso no sirve y hay que
   decidir otro antes de seguir. `pruebas/h4-previo.sh` (la puerta de antes de flashear) lo comprueba: con un
   paquete que trae el HAL real sobre una ROM que no lo tiene, no dice PASA sin esa propiedad a `1`.
2. Flashear h4-3b y arrancar. Con el stub Android no suena. Comprobar: `getprop ro.hardware.audio.primary` =
   `default`; en `dmesg`, `output level cap: AMPGAIN at most 11, boost off`; `pruebas/h1-explorar.sh`.
3. Con el stub, cerrar la duda de la carga de h4-3a (el TFA y la bomba de carga BQ25970 comparten el bus
   i2c-2): cargador de 5 W, `h1-explorar.sh`, un tono con `h4-altavoz.sh` y `h1-explorar.sh` otra vez. **Hasta
   cerrarla, con el HAL real no se enchufan el cargador de 45 W, el PD del ThinkPad ni el de 90 W**: con el
   HAL real cada sonido del sistema arranca y apaga el TFA por ese bus, tambien el de "cargando" justo al
   enchufar, y la negativa de los guiones con cargador rapido ya no lo cubre.
4. Con el stub, el tope del kernel de oido: `bash h4-altavoz.sh --si-quiero-sonar -40`. Tiene que sonar mucho
   mas bajo que en h4-3a, o no oirse. **Si suena igual o mas alto: parar.** El tope no atenua; no se sube de
   nivel ni se quita el stub. Si va bien: -34, -28 y -24, de uno en uno; a -24 debe quedar unos 9 dB por
   debajo del -40 de h4-3a.
5. Con el stub: `CONTROLES=1 bash h1-explorar.sh` (o `tinymix -D 0` a mano): lee todos los controles, lo que
   hara `audio_route_init`. Si eso reinicia el telefono, se sabe sin el HAL por medio.
6. Solo entonces: `adb shell setprop persist.vendor.openui.audio_hal_stub 0` y reiniciar, sin cargador rapido
   y con `adb root` a mano. Apuntar en que segundo salen la carga del `mixer_paths` en el logcat del HAL y
   `boot_completed` (el margen del freno), y pasar la lista de "Comprobar en el telefono".
7. Sonido por Android: `bash h4-sonido-android.sh --solo-estado` y despues `--si-quiero-sonar`, primero el
   volumen (bajo, medio, max) y luego el nivel del fichero. Sale con codigo 5 si el tono no llego al
   amplificador. No tocar `spk_guard_db` ni `ampgain_cap`. Con -40 dBFS no se oye nada con ningun volumen
   bajo o medio (silencio digital o 1 sobre 32767 tras la guarda): el guion dice el nivel que llega y, en
   `RESULTADO`, `guarda del HAL: 24 dB (vista en esta reproduccion), 1 salida arrancada en la ventana de la
   prueba, y en el volcado de la salida mientras sonaba`: mira todas las lineas `stream start` del logcat de
   la prueba (recogido antes de preguntar si se oyo, unos 6 s despues del tono) y la linea del volcado de la
   salida activa; una sola que no diga 24 dB atenuando es codigo 3. En `dmesg`, `amplifier started` sale
   ya tras quitar el mute (se espera AMPE=1 tambien en el primer sonido tras arrancar; antes daba AMPE=0) y
   con los dos registros de estado al final (`status xxxx xxxx`; en el apagado, `status before 0016 e2c2` es
   lo visto el 04-12 sin errores).

**Vuelta atras**, de menos a mas:

- `setprop persist.vendor.openui.audio_hal_stub 1` y reiniciar: el comportamiento de h4-3a (stub, tarjeta y
  amplificador presentes, `tinymix`/`tinyplay` a mano) sin reflashear. `0` o borrarla para volver.
- `persist.vendor.openui.audio_off=1` y reiniciar: sin audio del kernel y con el stub.
- El `vendor.img` de h4-3a.

**Comprobar en el telefono** (sin sonido primero)

0. Antes de nada, los pasos 1 a 5 de "Orden de la primera prueba" (con el stub).
1. `getprop ro.hardware.audio.primary` vacio; `grep audio.primary /proc/$(pidof android.hardware.audio.service)/maps`
   da `/vendor/lib/hw/audio.primary.sm6150.so`; `logcat -b all -d | grep -E 'audio_hw|msm8974_platform|audio_route|avc.*hal_audio'`.
2. audioserver y el servicio con el mismo pid un minuto despues; `dumpsys media.audio_policy` con el modulo
   primary y el altavoz; `dmesg` sin oops ni reinicios del ADSP.
3. `OpenUI speaker guard: ... 24 dB (gain 2067/32768)` en `dumpsys media.audio_flinger` (bajo `Hal stream
   dump:`; con `--hal`, otra vez al final) y, tras cada sonido, la linea `speaker guard: stream start: 24 dB
   (gain 2067/32768), samples attenuated: ...` en logcat. Sin la negativa `avc: denied { read } ...
   default_prop ... hal_audio_default` en `dmesg`. Se dedujo, sin verla nombrada, que era
   `audio_hal.in_period_size`, que el HAL ya no lee; si la negativa sigue, `logcat -b all -d | grep 'Access
   denied finding property'` nada mas arrancar (antes de que el bufer ruede) dice cual es.
4. `dumpsys media.audio_flinger`: la salida primaria es de deep buffer; al sonar, el PCM abierto es el 0
   (`/proc/asound/card0/pcm0p/sub0/hw_params`), no el 13.
5. Solo entonces un sonido: `pruebas/h4-sonido-android.sh` (paso 7 de arriba).

### Servicio de audio en 64 bits y calibracion ACDB (h4-3c)

Dos cambios sobre h4-3b2, que se prueban por separado. Compilado y comprobado con `readelf`/`nm`;
**sin probar en el telefono**. Lo de h4-3b de arriba que dice "32 bits", `/vendor/lib/hw` y "sin ACDB" queda
como historia de esa etapa: lo vigente es esto.

**64 bits**

- `BoardConfig.mk`: `$(call soong_config_set_bool,android_hardware_audio,run_64bit,true)`. Con esa variable
  `android.hardware.audio.service` deja de ser `prefer32` y se compila solo en 64 (misma ruta, mismo `.rc`,
  mismo servicio `vendor.audio-hal`). `hw_get_module()` busca entonces en `/vendor/lib64/hw`: el HAL que
  cuenta es `/vendor/lib64/hw/audio.primary.sm6150.so`.
- No arrastra nada mas: las copias de 64 bits de `android.hardware.audio@7.1-impl`,
  `android.hardware.audio.effect@7.0-impl`, `audio.primary.default` (el stub), `audio.r_submix.default`,
  `libsndmonitor` y las nueve `soundfx` ya se instalaban, y todos sus `NEEDED` se resuelven en 64.
- Las copias de 32 bits siguen instalandose (nadie las carga). Quitarlas es otro paso.
- El interruptor del stub (`persist.vendor.openui.audio_hal_stub=1`) funciona igual: `ro.hardware.audio.primary`
  no depende de la arquitectura y `audio.primary.default.so` esta en `/vendor/lib64/hw`.
- En MIUI este servicio era de 32 bits solo porque su HAL cerrado lo era.

**ACDB, detras de un interruptor (apagado por defecto)**

- Blobs (MIUI V13.0.2.0.RFDMIXM, por `proprietary-files.txt`): `vendor/lib64/libacdbloader.so`, `libaudcal.so`,
  `libacdbrtac.so`, `libadiertac.so`, `libacdb-fts.so` (solo 64 bits; QTI no publica su fuente) y los datos
  `vendor/etc/acdbdata/adsp_avs_config.acdb` y `vendor/etc/acdbdata/Tutu/Tutu_*_cal.acdb` (ocho).
- De donde sale `Tutu`: es una constante de `libacdbloader.so` (desensamblado de `acdb_loader_init_v4`). Orden:
  los ficheros de `persist.vendor.audio.calfile0..19` si existen; los `*.acdb` de `/vendor/etc/acdbdata`; y,
  si eso no dio mas de uno, los de `/vendor/etc/acdbdata/Tutu`. Ni el nombre de la tarjeta ni `hw_platform`
  intervienen en nuestro caso.
- **Interruptor:** `persist.vendor.openui.audio_acdb` (sin poner o 0: no; 1: si; hace falta reiniciar el
  telefono). Sin el, el HAL ni abre `libacdbloader.so` y se comporta como h4-3b2. Lo dice en logcat al arrancar
  (`platform_init: OpenUI: ACDB asked for ... loaded` / `not asked for`), al final de cada linea de la guarda
  (`acdb(on)` / `acdb(off)`) y, por cada calibracion que da al loader, `OpenUI: ACDB calibration sent:
  snd_device(...) acdb_id(...) app_type(...) rate(...) initialized(...)`. Esa linea sale tambien con
  `initialized(0)` (loader abierto, inicio fallido): solo las `initialized(1)` son calibraciones de verdad, y
  asi las cuentan los guiones.
- **La decision es una por arranque** (correccion tras la revision). El HAL no lee la persist sino
  `ro.vendor.openui.audio_acdb_boot`, que `init.target.rc` escribe una vez en `early-boot` a partir de ella
  (las persist se cargan en `post-fs-data`, antes; la clase `hal` arranca en `boot`, despues). Por que: el
  kernel conserva lo que le dio el loader aunque el HAL muera. Al cerrarse `/dev/msm_audio_cal` se llama al
  `dealloc` de cada tipo de calibracion, pero `AFE_TOPOLOGY_CAL_TYPE` (`q6afe.c`) y `ADM_TOPOLOGY_CAL_TYPE`
  (`msm-pcm-routing-v2.c`) estan registrados sin el: el par `acdb_id 10011 -> topologia AFE 0x1000b910` dura
  hasta reiniciar el telefono, y el HAL manda el `acdb_id` 10011 con o sin ACDB. Leyendo la persist, un
  servicio rearrancado tras `setprop ... 0` (lo natural si el loader lo hace caer) volvia con `acdb(off)` y la
  guarda de 24 dB mientras el ADSP seguia con el modulo del amplificador despues de la guarda. Con la copia,
  todos los procesos del HAL de un arranque deciden lo mismo (loader y guarda de ACDB), y **poner o quitar la
  ACDB solo vale tras `adb reboot`**. Los guiones dan la ACDB por activa si la copia de arranque lo dice,
  aunque la persist ya este a 0. `h1-paquete.sh` exige esa linea de init, tal cual, en los paquetes h4-3c.
- El altavoz usa el dispositivo ACDB de stock, **10011** (`SPKR_PHONE_SPKR_TUTU_MONO`), no el 15 de CLO
  (`gen_audio_xml.py`, `ACDB_FROM_STOCK`). Sin ACDB el numero no cambia nada (no hay calibracion registrada
  para ningun id), pero llega al kernel en el app type cfg y se ve en el logcat: en la etapa A es la otra
  diferencia con h4-3b2, ademas de los 64 bits.
- SELinux: ninguna regla nueva. `/dev/msm_audio_cal` y `/dev/msm_rtac` son `audio_device` (`/dev/msm_.*`) y
  `hal_audio_server` ya tiene `rw_file_perms`; `/dev/ion` (`allow hal_audio ion_device:chr_file r_file_perms`);
  `/vendor/etc/acdbdata` es `vendor_configs_file`; `/sys/devices/soc0` es `vendor_sysfs_soc`, legible;
  `/data/vendor/audio/acdbdata/delta` es `vendor_audio_data_file`; `persist.vendor.openui.*` es
  `vendor_default_prop`, legible por `hal_audio_default`. `/dev/diag` no se abre (grupo `oem_2901`): no hace
  falta para calibrar. **Sin ver en el telefono**: el primer arranque con la propiedad lo dira (fila de avc
  del audio en `h1-explorar.sh`).

**Lo que la ACDB le hace al altavoz, y la mitigacion**

Leido de `Tutu_Speaker_cal.acdb` (formato decodificado: `DPROPLUT`, `AFEILUT0`, `AGIILUT0`, `AVOLLUT0`), sin
ejecutar nada en el telefono:

- Topologia AFE del dispositivo 10011 (y del 15): `0x1000b910`, con el modulo `0x1000b911`: el algoritmo del
  amplificador del fabricante en el ADSP, con su parametro de activacion a 1 y 16 bloques de parametros. En
  stock trabaja con la realimentacion de corriente y tension del TFA9874; aqui correra **sin ella**. Su
  ganancia no se puede leer.
- Topologia COPP para musica (app type `0x11130`): `0x1000a100`, un modulo de Xiaomi, tampoco legible.
- Lo legible no anade ganancia: los parametros de ganancia documentados estan a la unidad (`0x2000`), la tabla
  de volumen (`AVOLLUT0`) es plana y PBE esta apagado.

Por eso, con ACDB:

1. el tope del kernel (`ampgain_cap=11`, sin boost) no se toca: es I2C, no depende del ADSP;
2. la guarda del HAL sube a **60 dB** (`persist.vendor.openui.spk_guard_acdb_db`, por defecto 60; ganancia
   32/32768): es el nivel de la primera prueba con ACDB, y el valor por defecto para que un arranque con
   `audio_acdb=1` al que se le olvido el `setprop` de 60 salga con 60 y no con el ultimo escalon. Bajar a 48
   (130/32768) y a 36 (519/32768) es un `setprop` explicito y un reinicio, de uno en uno. El HAL aplica
   el mayor de `spk_guard_db` y `spk_guard_acdb_db`, y la linea `stream start` lo ensena: `60 dB (gain
   32/32768), samples attenuated: ... acdb(on)`. Con ACDB un `spk_guard_acdb_db` por debajo de 24 se rechaza
   (linea de error y 60): las dos propiedades juntas no pueden dejar el altavoz con menos que la guarda de
   h4-3b. El minimo con el que los guiones dejan sonar con ACDB es 36: 12 dB de margen sobre los 24 pactados,
   un margen elegido, no deducido (un algoritmo de amplificador puede llevar mas de 12 dB de ganancia de
   afinado): por eso **la primera prueba con ACDB se hace con 60**, despues 48 y solo despues 36;
3. `vendor.audio.feature.spkr_prot.enable` sigue en `false` (h4-3f);
4. no se activa realimentacion ni VI, y nada escribe calibracion en el amplificador (ni MTP ni registros);
5. `pruebas/h4-sonido-android.sh` se niega a sonar con ACDB activa si la guarda en vigor es menor de 36 dB o
   no la puede ver; `pruebas/h1-explorar.sh` da RARO si con ACDB la guarda en vigor no llega a la pedida (60 dB
   con `spk_guard_acdb_db` sin poner; N con ella puesta a N, de 36 en adelante).

Riesgo que queda: el comportamiento del modulo `0x1000b911` sin realimentacion no se conoce (puede no hacer
nada, atenuar, o aplicar su ganancia de afinado). La guarda va antes y el tope del kernel despues, y ninguno
de los dos depende de el. Si hiciera falta, un modo intermedio (solo COPP, sin la topologia AFE) esta por
hacer.

**Lo que no se sabe o no se ha mirado** (ademas de lo anterior):

- Solo se ha decodificado la calibracion del dispositivo 10011 (y del 15) y del app type de musica. Los demas
  dispositivos que salen por el mismo `PRI_MI2S_RX` siguen con los `acdb_id` de CLO y su calibracion en los
  ficheros `Tutu` no esta mirada: `SND_DEVICE_OUT_SPEAKER` y `SPEAKER_REVERSE` llevan el 10011 de stock
  (`audio_platform_info_intcodec.xml`); `SPEAKER_SAFE`, `VOICE_SPEAKER` (llamada, VoIP), `VOICE_SPEAKER_2` y
  los combinados con auriculares, los de CLO (el XML o la tabla del HAL). Todos pasan por la guarda y por el
  tope del kernel.
- Con el loader cargado, `setParameters` con la clave `cal_data` (`platform_set_parameters` ->
  `acdb_set_audio_cal`) deja que un cliente de audioserver empuje calibracion al ADSP, despues de la guarda.
  Ya estaba en el HAL de CLO; lo acota solo el tope del kernel. Valorar rechazarla mientras no haya
  proteccion (h4-3f).
- El `libacdbloader.so` de 64 bits nunca corrio en la MIUI de este telefono (alli el servicio era de 32).
- Ruido esperable en el primer arranque con ACDB, que no es un fallo: el loader no puede abrir `/dev/diag`
  (sin el grupo `oem_2901`; por permisos, sin avc); `libadiertac` mira `/sys/kernel/debug` y
  `/proc/asound/card0/codecs` y puede dejar una avc de `debugfs`; tras `ACDB initialized` el HAL manda la
  calibracion del codec WCD por hwdep (no va al TFA).

**Vueltas atras:** `setprop persist.vendor.openui.audio_acdb 0` **y `adb reboot`** (sin ACDB; sin reiniciar
el telefono la ACDB sigue en el kernel y en el ADSP, el HAL sigue en `acdb(on)` y los guiones siguen exigiendo
36 dB; si el servicio de audio cae en bucle, no esperar: `setprop` y `adb reboot`); el stub
(`persist.vendor.openui.audio_hal_stub=1` y reiniciar); `persist.vendor.openui.audio_off=1` y reiniciar.

**Orden de prueba:** el del LEEME del paquete (`pruebas/h1-paquete.sh`, "ORDEN DE PRUEBA de h4-3c"): A, solo
64 bits con la ACDB apagada (tiene que comportarse como h4-3b2); B, telefono en silencio,
`spk_guard_acdb_db=60` (se pone a mano aunque ya sea el valor por defecto: asi consta en la propiedad),
`audio_acdb=1`, reinicio, y la escalera con 60, luego 48 y luego 36 dB. Con 36 dB cada
escalon tiene que sonar 12 dB **mas bajo** que el mismo de h4-3b2: si suena igual de fuerte, la ACDB ya anade
12 dB y se para ahi.

**Lo que `h1-paquete.sh` comprueba en `vendor.img` de un paquete h4-3c:** el servicio de audio es un ELF de 64
bits; `lib64/hw/audio.primary.sm6150.so` y `audio.primary.default.so`; las cinco librerias de ACDB y los 1+8
`.acdb`; ninguna `build.prop` pone propiedades `vendor.openui` (la ACDB nace apagada); los rc copian el
interruptor a su `ro.` de arranque una vez; `vendor.audio.feature.spkr_prot.enable=false`.

### La ACDB por piezas (h4-3c2)

En h4-3c B (ACDB entera) el primer stream del arranque dejo el ADSP sin contestar a ADM ni a ASM: `routing for
syream 1 failed`, `CMD_EOS failed`, timeouts de `q6asm` (0x10bcd) y `adm_close`, `ADSP_ENOTREADY` y despues
`ENEEDMORE`; el ADSP seguia ONLINE, ninguna salida arranco hasta reiniciar y el HAL reintentaba cada ~150 ms
(el amplificador se encendio unas 65 veces). Sospechoso principal: la topologia AFE `0x1000b910` del altavoz,
con el modulo TFADSP `0x1000b911`, que corre sin su configuracion de MIUI ni realimentacion; segundo, el COPP
MiSound `0x1000a100`. Para probarlo por piezas sin recompilar:

- **Kernel** (`techpack/audio`, en `q6_dlkm.ko` y `platform_dlkm.ko`): `/dev/msm_audio_cal` (por donde pasa
  toda calibracion de usuario, tambien la de 32 bits) deja fuera los tipos de la variante: a ALLOCATE,
  DEALLOCATE, PREPARE, SET y POST les contesta 0 sin pasarlos al driver; GET pasa. Lo que no llega deja al
  driver como sin ACDB: puerto AFE con la topologia por defecto del ADSP, COPP `0x10312` (null), POPP `0x10be4`.
  Una variante solo quita calibracion, nunca anade. Tipos que quita cada una (numero de `cal_type`):

  | Variante | Quita |
  |---|---|
  | `full` | nada (como h4-3c) |
  | `nothing` | todos (el loader abre e inicia, al ADSP no llega nada por `/dev/msm_audio_cal`; ver abajo) |
  | `no_afe` | AFE: 16, 17, 23, 24 y 45 (la topologia `0x1000b910`, su calibracion y el respaldo LSM). **El arreglo probable** |
  | `no_adm` | COPP: 9, 10, 11, 12 y los LSM 47, 48, 49 |
  | `no_asm` | POPP: 13, 14, 15 |
  | `no_custom` | las topologias propias: 10, 14, 24, 25, 39 (puede que las aperturas fallen al pedir topologias que no estan) |
  | `only_afe` | todo menos AFE, 21 (retardo), 37 (metainfo) y 39 |
  | `only_adm` | todo menos COPP, 37 y 39 |

  El control `OpenUI ACDB Cut` fija la variante una vez por arranque: la primera que se pone, o `full` si llega
  una calibracion antes; otra distinta despues da `-EBUSY` hasta reiniciar. Lineas del dmesg: `openui_cal: cut X
  latched (...)`, `openui_cal: cut X refused: Y is in force...`, y una vez por tipo `openui_cal: cal_type N
  dropped (cut X)` o `passed`. Y lo que corre cada stream: `openui: afe port 0x1000 topology ...`,
  `openui: adm topology 0x... fe .. be .. app_type .. acdb ..` y `openui: asm topology 0x... app_type ...`.
  Los tipos LSM de AFE y ADM (45, 47-49) van con su parte porque el driver los usa de respaldo:
  `afe_send_port_topology_id` prueba `AFE_LSM_TOPOLOGY_CAL_TYPE` si no hay topologia AFE, y
  `msm_routing_get_adm_topology` mira primero `ADM_LSM_TOPOLOGY_CAL_TYPE`.
  **Los dos modulos van juntos:** `platform_dlkm.ko` de h4-3c2 usa simbolos que solo exporta `q6_dlkm.ko` de
  h4-3c2; con el `q6_dlkm.ko` viejo no carga y no hay tarjeta de sonido. (Con `q6_dlkm.ko` nuevo y
  `platform_dlkm.ko` viejo no hay control y el HAL solo acepta `full`.)
  **`nothing` no es la ACDB apagada:** el loader se abre igual y hace cosas fuera de `/dev/msm_audio_cal`
  (controles del mixer como `Instance ID Support`, la calibracion del codec por hwdep). Si `nothing` tambien
  atasca el ADSP, la causa esta fuera del filtro, no en los tipos de calibracion.
- **HAL:** con la ACDB pedida, antes de abrir el loader pone el control con `ro.vendor.openui.audio_acdb_cut_boot`
  y lo relee. Si el kernel no tiene el control (kernel anterior) solo acepta `full`; si la variante no existe o el
  kernel tiene otra, **no abre el loader** (este arranque va sin calibracion, con la guarda de ACDB):
  `OpenUI: ACDB cut(X) NOT set (...)`. Bien: `OpenUI: ACDB cut(X) set in the kernel`. Las lineas de la guarda
  acaban en `acdb(on) cut(X)` (`cut(X,refused)` si no se pudo).
- **HAL, reintentos:** si `start_output_stream` falla, `speaker guard: stream start FAILED (ret N): usecase(..)
  devices(..) fails_in_row(N) acdb(..)`. La cuenta es de cada salida (`struct stream_out`) y la espera **solo
  con la ACDB**: tras 3 fallos seguidos de esa salida el HAL no la intenta durante 2 s, luego 4, 8... hasta 30 s
  (`speaker guard: stream start held off N ms after N failures in a row`; en ese rato su `out_write` devuelve
  error sin tocar PCM ni dispositivo). Las demas salidas no esperan: un A2DP o SCO que aun no esta listo
  (`-EAGAIN`) no deja sin tono ni alarma al altavoz. Sin la ACDB los fallos solo se apuntan y se reintenta
  siempre, como en h4-3c A. Cuando la salida arranca dice `stream started after N failures in a row: usecase(..)`
  y su cuenta vuelve a 0. La guarda (60 dB con ACDB) no cambia.
- **Guiones:** `h4-sonido-android.sh` mira desde el arranque si el ADSP esta atascado y si alguna salida no
  arranco, y se niega a sonar; si pasa en la ventana de la prueba, `*** STREAM NO ARRANCADO / ADSP ATASCADO: no
  se ha medido nada ***` y codigo 6. `h1-explorar.sh`: filas "ADSP atascado", "salidas de audio que no
  arrancan", "ACDB: variante de este arranque" y las topologias del ultimo stream.

**Orden de prueba:** el del LEEME del paquete ("ORDEN DE PRUEBA de h4-3c2"): un reinicio por variante (`nothing`,
`no_afe`, `no_adm`; despues `only_afe`, `only_adm`, `no_asm`), sin lanzar nada que suene, mirando solo el primer
stream del arranque (el sonido del desbloqueo: el telefono NO va en silencio, y ese sonido pasa por la guarda de
60 dB y el tope del kernel) con `h1-explorar.sh` y `h4-sonido-android.sh --solo-estado`. Una variante solo pasa
limpia si al menos una salida arranco con ella (la fila de salidas en OK con 1 o mas, la linea `openui: adm
topology` del kernel) y sin atasco; con ninguna salida los guiones dicen NOEV / "NINGUNA PROBADA": nada probado.
Vuelta atras: `setprop persist.vendor.openui.audio_acdb 0` y `adb reboot`. Solo si una variante pasa limpia, y
hablado, se suena con 60 dB. `h1-paquete.sh` exige en un paquete h4-3c2 la copia de la variante en los rc, una vez.

### Recursos del ADSP para MiSound y Dirac (h4-3c3)

Lo que dieron las pruebas de h4-3c2: con la ACDB, el COPP MiSound `0x1000a100` pide `misound_res.bin` a
`adsprpcd_audiopd` por FastRPC unos 30 ms tras abrir el stream (`apps_std_fopen_with_env failed ... for
misound_res.bin`); el fichero no estaba y, 1 s despues, `adm_matrix_map` daba timeout y el ADSP dejaba de contestar.
Con el kernel de h4-3c2 ese fallo no llegaba al HAL: la salida se daba por arrancada (`start_output_stream: exit`),
el PCM seguia en RUNNING con `hw_ptr` 0 y el amplificador quedaba encendido sin datos.

- **Imagen:** los cinco ficheros que la MIUI de stock lleva en `vendor/lib/rfsa/adsp` para audio, como modulos
  `prebuilt_rfsa` (`extract-files.py` los genera para cualquier `vendor/lib/rfsa/<dir>/X` de
  `proprietary-files.txt`): `misound_res.bin`, `misound_karaoke_res.bin`, `misound_karaokemix_res.bin`,
  `dirac_resource.dar` y `libdirac-capiv2.so` (Dirac va tambien: `adsp_avs_config.acdb` registra su modulo). Los de
  camara, sensores y aptX de esa carpeta, no. Sin rc, sin `ADSP_LIBRARY_PATH` y sin sepolicy, como en stock: la
  ruta es la de serie de `libadsprpc` (`;/vendor/lib/rfsa/adsp;/vendor/lib/rfsa/dsp;/vendor/dsp`) y los ficheros
  quedan como `vendor_file`.
- **Kernel** (`techpack/audio/asoc/msm-pcm-routing-v2.c`): si `adm_matrix_map` falla (`ret < 0`; si va bien
  devuelve los jiffies que sobraron), `msm_pcm_routing_reg_phy_stream` y su version compr devuelven el error, el
  prepare falla y el HAL lo ve (`pcm_prepare returned`, su `stream start FAILED` y la espera de h4-3c2). Linea del
  dmesg, una por COPP: `openui: matrix map failed ret N fe N session N port 0x.. copp N top 0x.. (phy_stream|compr|
  build_matrix)`. Los COPP abiertos se quedan en el mapa de la sesion para que el cierre los libere (como cuando falla
  `adm_open`); no se llama a `adm_close` en el error, que sumaria otro segundo de amplificador encendido.
  `build_matrix` (cambios de ruta con el stream ya abierto) solo lo apunta.
- **Guiones:** `h1-explorar.sh` anade las filas "rfsa/adsp de audio", "recursos del ADSP que faltan", "amplificador
  encendido sin flujo", "PCM en marcha sin avanzar y salidas sin escribir" y "tipos de calibracion que llegaron al
  kernel"; las salidas que dicen `exit` con el ADSP atascado ya no valen, y los avisos de calibracion ausente se
  juzgan frente a la mascara de la variante. `h4-sonido-android.sh` separa "reproducido" (el PCM avanza) de "oido",
  da el pico calculado frente al umbral de oido de la fase A (-48 dBFS), y un PCM en RUNNING con `hw_ptr` 0 es un
  stream no arrancado (codigo 6). `h1-paquete.sh` mira los cinco ficheros en la imagen de vendor y los exige en los
  paquetes h4-3c3 y posteriores.

Seguridad, sin cambios: `ampgain_cap=11`, guarda de 60 dB con ACDB, `spkr_prot` apagado, sin realimentacion VI ni
calibracion escrita al TFA, la ACDB apagada al nacer y las variantes de h4-3c2 como estaban.

**Orden de prueba:** el del LEEME del paquete ("ORDEN DE PRUEBA de h4-3c3"): flashear sin formatear con la ACDB
apagada y mirar las filas nuevas; despues `only_adm` con un reinicio y un solo desbloqueo (el sonido del
desbloqueo es el primer stream); `full` solo si `only_adm` sale limpia. Vuelta atras: `setprop
persist.vendor.openui.audio_acdb 0` y `adb reboot`. Que MiSound deje de atascar el ADSP con su fichero es lo que
se espera, no algo comprobado: con el fichero, MiSound procesa de verdad por primera vez.

**Limites conocidos del kernel de h4-3c3** (revision; sin medir): el puerto de atras se prepara y el TFA se
desmutea antes del prepare del front-end, asi que cada arranque fallido deja el amplificador encendido sin datos
el timeout del matrix map (~1 s estimado), hasta 3 intentos antes de la espera del HAL (solo con la ACDB; sin ella
se reintenta en cada escritura, a rafagas de ~1 s en vez de encendido continuo). Los guiones apuntan "el mas largo
sin flujo" y lo comparan con 1,5 s por intento: si lo pasa, h4-3c4 acorta la espera del matrix map en ese camino.
`build_matrix` (cambio de ruta con el stream abierto) sigue dejando el stream sin datos si falla: en la prueba de
`only_adm` no se cambia de dispositivo de audio. Dirac va por paridad con stock y en h4-3c2 nadie lo pidio: si
adsprpc lo nombra, los guiones lo cuentan aparte (una variable de mas).

**Ultrasonidos (apuntado, sin implementar).** En la MIUI: `vendor/lib/libultrasound.so` y
`vendor/lib64/libultrasound.so` (las dos arquitecturas); `sensors.mius.proximity.so` en 32 y 64 (la
necesita); `sensors.elliptic.so` solo en 64; la `libnotifyaudiohal.so` de 64 necesita `libultrasound` (ninguna de 32 la nombra);
`vendor/etc/elliptic_sensor.xml`, `vendor/etc/ultrasound.wav`, `vendor/bin/mi_ultrasound_test` (64) y el
modulo `audio_usf.ko`. El `audio.primary.sm6150.so` de stock nombra `libultrasound`/elliptic (la carga con
`dlopen`); el de CLO no. Con el servicio en 64 bits la pareja de stock que encaja es la de 64, que es
tambien donde esta `sensors.elliptic.so`: los 64 bits no cierran esa puerta. Los controles y caminos de
ultrasonidos siguen comentados en los XML (`tucana, ultrasound`); no borrarlos.

## Pendiente

- dtbo propia desde nuestras overlays (hoy, la de stock de vendor/xiaomi/tucana);
- audio: la tarjeta de sonido depende del ADSP y del WCD937x (h4-2); el HAL real esta desde h4-3b, solo con el
  altavoz y atenuado; desde h4-3c el servicio es de 64 bits y la ACDB esta detras de
  `persist.vendor.openui.audio_acdb` (entera, atasca el ADSP en el primer stream; desde h4-3c2, por piezas con
  `persist.vendor.openui.audio_acdb_cut`; desde h4-3c3, con los recursos de MiSound y Dirac en
  `/vendor/lib/rfsa/adsp`, sin probar). Faltan auricular, cascos y microfonos, la proteccion del altavoz en el
  ADSP, la proximidad por ultrasonidos y los cambios de Xiaomi del techpack (h4-3);
- sensores (H5; de momento el demonio del PD, detras de `vendor.openui.sensorspd`, y su registro,
  `/vendor/etc/sensors/sns_reg_config` y `config/*.json`: faltan `sensors.qti`, el HAL y `/data/vendor/sensors`), modem y Wi-Fi como modulo (H6, paso 28), Bluetooth (H8), huella (H9) y camara (H10);
- HAL de salud propio (hoy, el de ejemplo de AOSP: DV21) y video OMX (`TARGET_DISABLE_OMX_VIDEO`);
- enlaces `/firmware`, `/dsp` y `/bt_firmware` de la raiz, solo si un blob los pide (`BOARD_ROOT_EXTRA_SYMLINKS`);
- `PRODUCT_ADB_KEYS` y el super si hiciera falta (DV15).
