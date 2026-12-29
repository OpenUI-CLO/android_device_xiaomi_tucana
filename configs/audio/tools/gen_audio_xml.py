#!/usr/bin/env python3
# Generates the audio XML of tucana from the ones of CLO (primary-hal,
# configs/msmsteppe), which describe the sm6150 IDP with its WSA881x speakers. tucana has the
# same internal codec (bolero + wcd937x) but its speaker is a TFA9874 on PRI_MI2S_RX, so:
#
#   mixer_paths_idp.xml
#     - "WSA_CDC_DMA_RX_0 Audio Mixer MultiMediaN" becomes "PRI_MI2S_RX Audio Mixer MultiMediaN";
#     - the controls of the WSA macro and of the WSA881x (WSA*, SpkrLeft*, SpkrRight*) are
#       commented out: that hardware is not there, and neither is its echo reference;
#     - what would reach PRI_MI2S_RX without passing through out_write() of the HAL (compress
#       offload, mmap, voice, port mixers, loopback) is commented out: the speaker guard of the
#       HAL cannot attenuate it;
#     - PRIM_MI2S_RX Channels/SampleRate/Format get the values of stock (Two, KHZ_48, S24_LE);
#     - default values that are not items of their enum in our kernel are replaced by the item
#       audio_route falls back to;
#     - headphones: companders off and a fixed gain of the PA below the top of its scale (no
#       calibration is loaded), default gain at the bottom, 24 bits and class H Hi-Fi mode; no
#       path turns a compander of the headphones on;
#     - microphones: paths amic1 and amic4 of stock; handset-mic and speaker-mic use the main
#       analog microphone instead of the digital ones of the IDP; the capture gain that stock
#       gets from its calibration is set in the microphone paths (not in the file of the boots
#       with the calibration, below);
#     - handset: the earpiece of tucana hangs from the wcd937x (EAR), as in stock: device path
#       taken from stock and one "<usecase> handset" path for each "<usecase> headphones";
#       by default ear mode is off and the gain of its PA is at the bottom of the scale; the
#       path sets a fixed gain below the one of stock (no calibration is loaded; the file of
#       the boots with the calibration has the gain of stock, below);
#     - stereo/reinforcement with the speaker (enabled by default, the HAL decides): device path
#       "handset-stereo", the earpiece as the second channel at G_6_DB (high-passed at 500 Hz in
#       the HAL), and the "speaker-and-handset-stereo" paths of deep-buffer, low-latency and ull
#       playback; the INT0 mix input it uses is closed by default;
#     - the ultrasound controls and paths of stock are appended, commented out (see the note
#       written with them).
#   mixer_paths_idp_acdb.xml
#     - the file the HAL loads instead when the boot asks for the ADSP calibration
#       (persist.vendor.openui.audio_acdb=1): mixer_paths_idp.xml without the capture gain of
#       the microphone paths, and with the gain of stock for the PA of the earpiece in the
#       'handset' path. Nothing else differs; every other output control is the same in both.
#   audio_platform_info_intcodec.xml
#     - interface WSA_CDC_DMA_RX_0 becomes PRI_MI2S_RX; the handset devices go to
#       backend "handset" on RX_CDC_DMA_RX_0;
#     - the two devices of the stereo with the speaker, which CLO does not have;
#     - input_mic_max_count 1 and the capture devices that had no back end.
#
# Use:  gen_audio_xml.py <clo configs/msmsteppe> <stock vendor/etc> <output dir>
# Nothing is downloaded and stock files are only read.
import re
import sys

clo, stock, out = sys.argv[1:4]

CTL = re.compile(r'^(\s*)<ctl name="([^"]*)"(.*?)value="([^"]*)"\s*/>\s*$')
PATH_OPEN = re.compile(r'^\s*<path name="([^"]*)"\s*>\s*$')
PATH_CLOSE = re.compile(r'^\s*</path>\s*$')

def off(line, why):
    body = line.strip().replace('--', '- -')
    indent = line[:len(line) - len(line.lstrip())]
    return '%s<!-- tucana, %s: %s -->\n' % (indent, why, body)

NOT_IN_KERNEL = ('RX_Native',)
# Default values (top level of <mixer>) that tucana changes: name -> (value, note).
DEFAULTS = {
    # CLO writes strings that are not items of these enums in our kernel (sm6150.c, wcd937x.c).
    # audio_route then warns and takes item 0, which is what is spelled out here.
    'TX_CDC_DMA_TX_3 Format': ('S16_LE', 'not an item of this enum in our kernel'),
    'RDAC3_MUX': ('RX1', 'not an item of this enum in our kernel'),
    'ADC2 MUX': ('INP2', 'not an item of this enum in our kernel'),
    # Headphones: the gain of the PA is the lowest unless a path sets it, so that a path that
    # forgets it plays low, never at the top of the scale.
    'HPHL Volume': ('0', 'the highest gain; here the lowest, the paths set theirs'),
    'HPHR Volume': ('0', 'the highest gain; here the lowest, the paths set theirs'),
    # Microphones: idle analog gain of stock. The microphone paths set the one they record with.
    'ADC1 Volume': ('8', 'this is the one of stock'),
    'ADC2 Volume': ('8', 'this is the one of stock'),
    'ADC3 Volume': ('8', 'this is the one of stock'),
}
# Defaults with a value that is neither the one of CLO nor the one of stock: 24 bits and the
# class H Hi-Fi mode for the headphones.
HIFI_DEFAULTS = {
    'RX_CDC_DMA_RX_0 Format': ('S24_LE', '24-bit Hi-Fi bus on WCD937x'),
    'RX HPH Mode': ('CLS_H_HIFI', 'WCD937x Class-H Hi-Fi mode'),
}
HPH_MODE_TITLE = ('<!-- Headphone Default mode - AB -->', '<!-- Headphone Default mode - HiFi -->')
# Microphones: tucana has no digital ones. Main (bottom) on AMIC1/ADC1, headset on AMIC2/ADC2
# (amic2 of CLO), second (top) on AMIC4/ADC3. Controls of stock.
# Capture gain: stock records with 'ADCn Volume' 6 to 12 and gets about 20 dB more from the
# ADSP calibration, which is not loaded here. Measured on the phone, 'ADCn Volume' is 1.5 dB a
# step and 'TX_DEC0 Volume' 1 dB a step, and with 8 and 84 (0 dB) speech is recorded some
# 18 dB too low. So the paths record with the analog gain stock uses for voice recording and
# make up the rest in the decimator: +6 dB and +12 dB.
# With the calibration loaded the ADSP adds its own gain on top (measured: 23 to 27 dB more at
# a moderate level, full scale at a high one), so the file of those boots leaves these lines
# out and the paths record at the idle values, 8 and 84.
MIC_ADC = '12'
MIC_DEC = '96'
MIC_ADC_IDLE = '8'
MIC_DEC_IDLE = '84'
MIC_GAIN_NOTE = '        <!-- tucana: capture gain, no calibration loaded -->\n'
MIC_GAIN = '''        <ctl name="ADC%%s Volume" value="%s" />
        <ctl name="TX_DEC0 Volume" value="%s" />
''' % (MIC_ADC, MIC_DEC)
AMIC_PATHS = '''    <!-- tucana: analog microphones, as in stock (amic1 main, amic4 top) -->
    <path name="amic1">
        <ctl name="TX DEC0 MUX" value="SWR_MIC" />
        <ctl name="TX SMIC MUX0" value="ADC0" />
        <ctl name="TX_CDC_DMA_TX_3 Channels" value="One" />
        <ctl name="TX_AIF1_CAP Mixer DEC0" value="1" />
        <ctl name="ADC1_MIXER Switch" value="1" />
''' + MIC_GAIN % '1' + '''    </path>

    <path name="amic4">
        <ctl name="TX DEC0 MUX" value="SWR_MIC" />
        <ctl name="TX SMIC MUX0" value="ADC3" />
        <ctl name="TX_CDC_DMA_TX_3 Channels" value="One" />
        <ctl name="TX_AIF1_CAP Mixer DEC0" value="1" />
        <ctl name="ADC3_MIXER Switch" value="1" />
''' + MIC_GAIN % '3' + '''    </path>

'''
# Device paths that point to a digital microphone in CLO: path -> (of CLO, of tucana). One
# microphone each for now, the main one, as stock does for speaker-mic.
MIC_PATHS = {
    'speaker-mic': ('dmic1', 'amic1'),
    'handset-mic': ('dmic3', 'amic1'),
    'voice-tty-vco-handset-mic': ('dmic3', 'amic1'),
}
# Headphones (wcd937x, HPHL/HPHR). No ADSP calibration is loaded, so the companders stay off and
# the gain of the PA comes from its register, as in stock: 'HPHL/HPHR Volume' 13 of 0..20. The
# back end stays at 48 kHz (stock runs it at 96 kHz).
HPH_VOLUME = '13'
PATH_VALUES = {
    'headphones': {'RX_COMP1 Switch': '0', 'RX_COMP2 Switch': '0',
                   'HPHL_COMP Switch': '0', 'HPHR_COMP Switch': '0'},
    # Left only, for TTY calls. It sets no gain: it plays with the default one, the lowest.
    'tty-headphones': {'RX_COMP1 Switch': '0', 'HPHL_COMP Switch': '0'},
}
PATH_BEFORE = {
    ('headphones', 'HPHL_RDAC Switch'): [
        '        <!-- tucana: fixed gain of the PA, companders off (no calibration loaded) -->\n',
        '        <ctl name="HPHL Volume" value="%s" />\n' % HPH_VOLUME,
        '        <ctl name="HPHR Volume" value="%s" />\n' % HPH_VOLUME,
    ],
    # amic2 is the path of CLO: same capture gain as the built-in microphones.
    ('amic2', 'TX DEC0 MUX'): [
        MIC_GAIN_NOTE,
    ] + (MIC_GAIN % '2').splitlines(True),
}
# Paths that CLO leaves empty and the HAL applies with the headphones: values of stock, except
# the high quality mode, which is Hi-Fi.
PATH_FILL = {
    'hph-highquality-mode': [('RX_HPH_PWR_MODE', 'LOHIFI'), ('RX HPH Mode', 'CLS_H_HIFI'),
                             ('HiFi Filter', '1')],
    'hph-lowpower-mode': [('RX_HPH_PWR_MODE', 'ULP'), ('RX HPH Mode', 'CLS_H_LOHIFI')],
    'spkr-vi-record': [('PRI_MI2S_RX_VI_FB_MUX', 'PRI_MI2S_TX')],
}
PATH_FILL_NOTE = {'hph-highquality-mode': 'WCD937x Hi-Fi mode with HiFi filter enabled'}
# Earpiece (wcd937x, EAR). Items of 'EAR PA GAIN' in the kernel (wcd937x_ear_pa_gain_text),
# loudest first; 'G_7P5_DB' is how it spells -7.5 dB. audio_route takes item 0, the loudest,
# for a string it does not know, so every value written is checked against this list.
EAR_PA_GAINS = (
    'G_6_DB', 'G_4P5_DB', 'G_3_DB', 'G_1P5_DB', 'G_0_DB',
    'G_M1P5_DB', 'G_M3_DB', 'G_M4P5_DB',
    'G_M6_DB', 'G_7P5_DB', 'G_M9_DB',
    'G_M10P5_DB', 'G_M12_DB', 'G_M13P5_DB',
    'G_M15_DB', 'G_M16P5_DB', 'G_M18_DB',
)
EAR_MODES = ('OFF', 'ON')
# Defaults. The kernel starts with the gain at the top: without a default a path that forgets
# the gain would play there. Ear mode is a flag of the driver that stays as last written.
EAR_GAIN_DEFAULT = 'G_M18_DB'
EAR_MODE_DEFAULT = 'OFF'
# Gain of the 'handset' path. Stock has G_6_DB, the top of the scale, with its calibration.
# Without the calibration (mixer_paths_idp.xml) the path plays 6 dB lower, at G_0_DB; the file
# of the boots that load it (mixer_paths_idp_acdb.xml) has the gain of stock; a boot that
# asks for the ACDB and does not get it initialised goes back to the plain file (HAL,
# platform_init). Never above G_6_DB. Keep both different from the default: audio_route only writes a control whose value
# changes, and that difference makes it write the gain at every enable and disable.
EAR_GAIN_HANDSET = 'G_0_DB'
EAR_GAIN_HANDSET_ACDB = 'G_6_DB'
assert len(set(EAR_PA_GAINS)) == 17 and EAR_PA_GAINS[0] == 'G_6_DB'
assert EAR_GAIN_DEFAULT in EAR_PA_GAINS and EAR_MODE_DEFAULT in EAR_MODES
for g in (EAR_GAIN_HANDSET, EAR_GAIN_HANDSET_ACDB):
    assert g in EAR_PA_GAINS and g != EAR_GAIN_DEFAULT, g
# Index 0 is the loudest: the gain of the ACDB file is not lower than the one of the plain file.
assert EAR_PA_GAINS.index(EAR_GAIN_HANDSET_ACDB) <= EAR_PA_GAINS.index(EAR_GAIN_HANDSET)
assert EAR_GAIN_HANDSET_ACDB != EAR_GAIN_HANDSET
EAR_NOTE_HANDSET = '        <!-- tucana: earpiece on the EAR output of the wcd937x, controls as in stock except the gain of the PA -->\n'
EAR_NOTE_HANDSET_ACDB = '        <!-- tucana: earpiece on the EAR output of the wcd937x, controls as in stock -->\n'
EAR_GAIN_NOTE = '        <!-- tucana: stock has G_6_DB, the highest gain, with its calibration; not loaded here -->\n'
EAR_GAIN_NOTE_ACDB = '        <!-- tucana: G_6_DB as in stock; these boots load its calibration -->\n'
EAR_GAIN_LINE = '        <ctl name="EAR PA GAIN" value="%s" />\n'
# OpenUI: stereo/reinforcement with the speaker. The HAL device speaker-and-handset-stereo
# splits into the speaker (PRI_MI2S_RX, channel 0) and handset-stereo (RX_CDC_DMA_RX_0 at two
# channels, the earpiece plays channel 1, always high-passed at 500 Hz in the HAL). The port only
# runs with both channels read, so RX0 goes to the INT0 mix input at its lowest gain (-84 dB,
# 'RX_RX0 Mix Digital Volume' 0). Controls of 'handset' plus the ones of that mix input;
# 'HPHL_COMP Switch' 0 because a compander on it makes the kernel ignore 'EAR PA GAIN'. Gain:
# G_6_DB (same ceiling as stock handset, verified clean at full volume with the 500 Hz HPF),
# the same in both files (the HAL never picks the device in boots with the ACDB), never above
# G_6_DB, and different from the default (see above).
EAR_GAIN_STEREO = 'G_6_DB'
assert EAR_GAIN_STEREO in EAR_PA_GAINS and EAR_GAIN_STEREO != EAR_GAIN_DEFAULT
assert EAR_PA_GAINS.index(EAR_GAIN_STEREO) >= EAR_PA_GAINS.index('G_6_DB')
MIX_MUX = 'RX INT0_2 MUX'
MIX_VOL = 'RX_RX0 Mix Digital Volume'
MIX_VOL_MIN = '0'
STEREO_DEV = 'handset-stereo'
STEREO_COMBO = 'speaker-and-handset-stereo'
STEREO_PATH = ('''    <path name="%s">
        <!-- tucana: earpiece as channel 1 of the stereo with the speaker; RX0 to the INT0 mix
             input at -84 dB so that the two-channel port runs -->
        <ctl name="RX_EAR Mode" value="ON" />
        <ctl name="RX_MACRO RX0 MUX" value="AIF1_PB" />
        <ctl name="RX_MACRO RX1 MUX" value="AIF1_PB" />
        <ctl name="RX_CDC_DMA_RX_0 Channels" value="Two" />
        <ctl name="RX INT0_1 MIX1 INP0" value="RX1" />
        <ctl name="%s" value="%s" />
        <ctl name="%s" value="RX0" />
        <ctl name="RX_RX0 Digital Volume" value="84" />
        <ctl name="RX_COMP1 Switch" value="0" />
        <ctl name="RX_COMP2 Switch" value="0" />
        <ctl name="HPHL_COMP Switch" value="0" />
        <ctl name="RX INT0 DEM MUX" value="CLSH_DSM_OUT" />
        <ctl name="EAR_RDAC Switch" value="1" />
        <ctl name="RDAC3_MUX" value="RX1" />
''' % (STEREO_DEV, MIX_VOL, MIX_VOL_MIN, MIX_MUX)
    + EAR_GAIN_LINE % EAR_GAIN_STEREO + '    </path>\n')
STEREO_NOTE = '        <!-- tucana: stereo with the speaker (not in CLO) -->\n'
STEREO_COMBO_PATH = ('''    <path name="%s">
''' + STEREO_NOTE + '''        <path name="%s" />
        <path name="speaker" />
    </path>
''') % (STEREO_COMBO, STEREO_DEV)
# Use cases the HAL may play on the combination (they go through out_write).
STEREO_USECASES = ('deep-buffer-playback', 'low-latency-playback', 'audio-ull-playback')
STEREO_UC_PATH = '''    <path name="%s %s">
''' + STEREO_NOTE + '''        <path name="%s handset" />
        <path name="%s" />
    </path>
'''
stereo_done = []
path_done = set()
defaults_done = set()
NO_WSA = 'no WSA881x'
GUARD = 'closed (not through out_write)'
# Echo reference of the speaker and of the earpiece: CLO takes it from the WSA back end, which
# never runs here, and the kernel has no item for PRI_MI2S_RX. Those paths are left empty: no
# echo cancellation on the speaker until a reference is chosen.
NO_EC = 'no echo reference for this output yet'
ec_off = set()

def stock_path_body(fname, name):
    """ctl lines of a top-level path of a stock file."""
    res, inside = [], False
    for l in open(stock + '/' + fname, encoding='utf-8', errors='replace'):
        m = PATH_OPEN.match(l)
        if m and m.group(1) == name:
            inside = True
            continue
        if inside:
            if PATH_CLOSE.match(l):
                break
            if CTL.match(l):
                res.append('        ' + l.strip() + '\n')
    assert res, name
    return res

def stock_lines(fname, first, last):
    ls = open(stock + '/' + fname, encoding='utf-8', errors='replace').readlines()
    return ls[first - 1:last]

# ---------------------------------------------------------------- mixer paths
src = open(clo + '/mixer_paths_idp.xml', encoding='utf-8').readlines()
dst = []
cur = None          # top-level path we are in
cur_start = None    # index in dst of its opening line
names = set()
for l in src:
    m = PATH_OPEN.match(l)
    if m:
        names.add(m.group(1))
skip_body = False
for l in src:
    mo = PATH_OPEN.match(l)
    if mo and cur is None:
        cur = mo.group(1)
        if cur == 'amic2':
            assert 'amic1' not in names and 'amic4' not in names
            dst.append(AMIC_PATHS)
            path_done.add('amic')
        cur_start = len(dst)
        dst.append(l)
        if cur == 'handset':
            dst.append(EAR_NOTE_HANDSET)
            n_gain = 0
            for b in stock_path_body('mixer_paths_overlay_static.xml', 'handset'):
                mb = CTL.match(b)
                if mb.group(2) == 'EAR PA GAIN':
                    assert mb.group(4) == EAR_PA_GAINS[0] == EAR_GAIN_HANDSET_ACDB, b
                    dst.append(EAR_GAIN_NOTE)
                    b = EAR_GAIN_LINE % EAR_GAIN_HANDSET
                    n_gain += 1
                dst.append(b)
            assert n_gain == 1, n_gain
            skip_body = True
        if cur in PATH_FILL:
            dst.append('        <!-- tucana: %s -->\n' % PATH_FILL_NOTE.get(cur, 'as in stock; empty in CLO'))
            for n, v in PATH_FILL[cur]:
                dst.append('        <ctl name="%s" value="%s" />\n' % (n, v))
            path_done.add(cur)
        continue
    if PATH_CLOSE.match(l) and cur is not None:
        dst.append(l)
        body = dst[cur_start:]
        if cur.endswith(' headphones'):
            twin = cur[:-len('headphones')] + 'handset'
            # The call paths also open the capture side, which is the same for the handset.
            if twin not in names and all('RX_CDC_DMA_RX_0' in b or '_Tx Mixer ' in b for b in body if CTL.match(b)):
                dst.append('\n')
                dst.append(body[0].replace(cur, twin))
                dst.extend(body[1:])
                names.add(twin)
        # Stereo paths, each after the ones it includes.
        stereo_add = None
        uc = cur[:-len(' speaker-and-headphones')]
        if cur == 'handset':
            stereo_add = (STEREO_DEV, STEREO_PATH)
        elif cur == 'speaker-and-headphones':
            stereo_add = (STEREO_COMBO, STEREO_COMBO_PATH)
        elif cur.endswith(' speaker-and-headphones') and uc in STEREO_USECASES:
            assert uc in names and uc + ' handset' in names, uc
            stereo_add = (uc + ' ' + STEREO_COMBO, STEREO_UC_PATH % (uc, STEREO_COMBO, uc, uc))
        if stereo_add:
            assert stereo_add[0] not in names, stereo_add[0]
            names.add(stereo_add[0])
            stereo_done.append(stereo_add[0])
            dst.append('\n')
            dst.append(stereo_add[1])
        cur = None
        skip_body = False
        continue
    if skip_body:
        if CTL.match(l):
            dst.append(off(l, 'path of the IDP' if not re.search('WSA|Spkr', l) else NO_WSA))
        else:
            dst.append(l)
        continue
    mc = CTL.match(l)
    if not mc:
        if cur in MIC_PATHS and '<path name="%s" />' % MIC_PATHS[cur][0] in l:
            old, new = MIC_PATHS[cur]
            l = '%s <!-- tucana: CLO has %s, no digital microphones here -->\n' % (
                l.rstrip().replace(old, new), old)
            path_done.add(cur)
        dst.append(l.replace(*HPH_MODE_TITLE))
        continue
    name, value = mc.group(2), mc.group(4)
    if (cur, name) in PATH_BEFORE:
        dst.extend(PATH_BEFORE[(cur, name)])
        path_done.add((cur, name))
    if cur in PATH_VALUES and name in PATH_VALUES[cur]:
        new = PATH_VALUES[cur][name]
        assert new != value, name
        dst.append('%s<ctl name="%s" value="%s" /> <!-- tucana: CLO has %s -->\n'
                   % (mc.group(1), name, new, value))
        path_done.add((cur, name))
        continue
    if cur is None and name in DEFAULTS:
        new, why = DEFAULTS[name]
        assert name not in defaults_done and new != value, name
        defaults_done.add(name)
        dst.append('%s<ctl name="%s" value="%s" /> <!-- tucana: CLO has %s, %s -->\n'
                   % (mc.group(1), name, new, value, why))
        continue
    if cur is None and name in HIFI_DEFAULTS:
        new, why = HIFI_DEFAULTS[name]
        assert name not in defaults_done and new != value, name
        defaults_done.add(name)
        dst.append('%s<ctl name="%s" value="%s" /> <!-- tucana: %s -->\n' % (mc.group(1), name, new, why))
        continue
    mm = re.match(r'^WSA_CDC_DMA_RX_0 Audio Mixer (MultiMedia\d+)$', name)
    if mm:
        new = l.replace('WSA_CDC_DMA_RX_0 Audio Mixer', 'PRI_MI2S_RX Audio Mixer')
        if cur and (cur.startswith('compress-offload-playback') or cur.startswith('mmap-playback')):
            dst.append(off(new, GUARD))
        else:
            dst.append(new)
        continue
    if re.match(r'^WSA_CDC_DMA_RX_0(_Voice Mixer|_DL_HL)', name):
        dst.append(l.replace('WSA_CDC_DMA_RX_0', 'PRI_MI2S_RX'))
        continue
    if re.match(r'^WSA_CDC_DMA_RX_0 Port Mixer', name):
        new = l.replace('WSA_CDC_DMA_RX_0', 'PRI_MI2S_RX')
        dst.append(off(new, GUARD))
        continue
    if re.match(r'^AUDIO_REF_EC_UL\d+ MUX$', name) and value.startswith('WSA_'):
        assert cur is not None
        ec_off.add(cur)
        dst.append(off(l, NO_EC))
        continue
    if name == 'EC Reference Channels' and cur in ec_off:
        dst.append(off(l, NO_EC))
        continue
    if re.match(r'^(WSA|SpkrLeft|SpkrRight)', name):
        dst.append(off(l, NO_WSA))
        continue
    if name in NOT_IN_KERNEL:
        dst.append(off(l, 'control not in our 4.14 kernel (tools/check_mixer_controls.py)'))
        continue
    dst.append(l)

assert defaults_done == set(DEFAULTS) | set(HIFI_DEFAULTS), defaults_done
assert len(ec_off) == 4, ec_off
path_want = set(PATH_FILL) | set(PATH_BEFORE) | set(MIC_PATHS) | {'amic'} | {(p, n) for p in PATH_VALUES for n in PATH_VALUES[p]}
assert path_done == path_want, path_want ^ path_done
assert stereo_done == [u + ' ' + STEREO_COMBO for u in STEREO_USECASES] + [STEREO_DEV, STEREO_COMBO], stereo_done
text =''.join(dst)
# With a compander on, the gain of the PA no longer comes from 'HPHL/HPHR Volume'.
for l in text.split('\n'):
    mc = CTL.match(l)
    assert not (mc and re.match(r'^(RX_COMP\d|HPH[LR]_COMP) Switch$', mc.group(2))
                and mc.group(4) != '0'), l

defaults = '''
    <!-- tucana: the speaker amplifier (TFA9874) hangs from PRI_MI2S_RX. Same back end
         configuration as stock: 24 bits in 32-bit slots. -->
    <ctl name="PRIM_MI2S_RX Channels" value="Two" />
    <ctl name="PRIM_MI2S_RX SampleRate" value="KHZ_48" />
    <ctl name="PRIM_MI2S_RX Format" value="S24_LE" />
    <!-- tucana: TFA9874 VI feedback on PRI_MI2S_TX (48 kHz, 2 ch V/I, 32-bit slots / S24_LE as in stock) -->
    <ctl name="PRIM_MI2S_TX Channels" value="Two" />
    <ctl name="PRIM_MI2S_TX SampleRate" value="KHZ_48" />
    <ctl name="PRIM_MI2S_TX Format" value="S24_LE" />
    <ctl name="PRI_MI2S_RX_VI_FB_MUX" value="ZERO" />
    <!-- tucana: power mode of the headphones path, as in stock (not in CLO) -->
    <ctl name="RX_HPH_PWR_MODE" value="ULP" />
    <!-- tucana: the analog microphone inputs are off unless a path opens them (not in CLO) -->
    <ctl name="ADC1_MIXER Switch" value="0" />
    <ctl name="ADC3_MIXER Switch" value="0" />
    <!-- tucana: earpiece. Ear mode off, as in stock, and the gain of its PA at the bottom of
         the scale unless a path sets it: the kernel starts at the top (not in CLO) -->
    <ctl name="RX_EAR Mode" value="%s" />
    <ctl name="EAR PA GAIN" value="%s" />
    <!-- tucana: INT0 mix input closed and at its lowest gain unless a path opens it
         (handset-stereo); written here so that every reset goes back to them (not in CLO) -->
    <ctl name="%s" value="ZERO" />
    <ctl name="%s" value="%s" />
    <!-- tucana: route only channel 0 to both slots of PRI_MI2S_RX so TFADSP does not mix
         the high-passed earpiece channel into the bottom speaker during stereo playback -->
    <ctl name="MultiMedia1 Channel1" value="PRI_MI2S_RX" />
    <ctl name="MultiMedia1 Channels" value="2" />
    <ctl name="MultiMedia1 Channel Rule" value="0" />
    <ctl name="MultiMedia1 Output Channel1" id="0" value="16384" />
    <ctl name="MultiMedia1 Output Channel2" id="0" value="16384" />
    <ctl name="MultiMedia1 Channel Mixer" value="Enable" />
''' % (EAR_MODE_DEFAULT, EAR_GAIN_DEFAULT, MIX_MUX, MIX_VOL, MIX_VOL_MIN)
key = '<mixer>\n'
assert text.count(key) == 1
text = text.replace(key, key + defaults, 1)

us = []
us.append('''
    <!-- tucana, ultrasound proximity (kept for later, do not delete).
         These are the controls and paths of stock (mixer_paths_idp.xml of MIUI) for the
         ultrasound proximity sensor: the earpiece plays the carrier through RX_CDC_DMA_RX_1 at
         96 kHz and the top microphone is captured through TX_CDC_DMA_TX_4. They are commented
         out because the "Ultrasound ..." and "Mi_Ultrasound ..." controls belong to the
         Elliptic/MIUS drivers of the stock kernel, which our kernel does not have, and because
         the HAL of CLO has no use case that applies these paths. PRI_MI2S_TX is not used here
         and is left untouched for it. -->
''')
def stock_ultrasound():
    ls = open(stock + '/mixer_paths_idp.xml', encoding='utf-8', errors='replace').readlines()
    res, inside, seen_path = [], False, False
    for l in ls:
        if not seen_path and PATH_OPEN.match(l):
            seen_path = True
        if not seen_path:
            # default values: the block between the two stock notes
            if 'Add the Ultrasound mixer controls' in l:
                inside = True
            if inside:
                res.append(l)
            if 'for mius end' in l:
                inside = False
            continue
        m = PATH_OPEN.match(l)
        if m and m.group(1).startswith('ultrasound'):
            inside = True
        if inside:
            res.append(l)
            if PATH_CLOSE.match(l):
                inside = False
    return res

n_us = 0
for l in stock_ultrasound():
    s = l.strip()
    if not s:
        continue
    if s.startswith('<!--') and s.endswith('-->'):
        s = '(stock note) ' + s[4:-3].strip()
    elif '<!--' in s or '-->' in s:
        s = '(stock note) ' + s.replace('<!--', '').replace('-->', '').strip()
    us.append('    <!-- tucana, ultrasound: %s -->\n' % s.replace('--', '- -'))
    n_us += 1
assert n_us > 60, n_us
key = '</mixer>'
assert text.count(key) == 1
text = text.replace(key, ''.join(us) + key)

head = '''<!-- OpenUI, tucana: GENERATED from configs/msmsteppe/mixer_paths_idp.xml of the audio HAL of
     CLO by configs/audio/tools/gen_audio_xml.py; change the generator, not this file. Every
     line that differs from CLO carries a "tucana" note. -->
'''
i = text.index('<mixer>')
text = text[:i] + head + text[i:]
# Earpiece: what the file really writes (commented lines aside), default first.
ear_gains = re.findall(r'^[ \t]*<ctl name="EAR PA GAIN" value="([^"]*)"', text, re.M)
ear_modes = re.findall(r'^[ \t]*<ctl name="RX_EAR Mode" value="([^"]*)"', text, re.M)
assert ear_gains == [EAR_GAIN_DEFAULT, EAR_GAIN_HANDSET, EAR_GAIN_STEREO], ear_gains
assert ear_modes == [EAR_MODE_DEFAULT, 'ON', 'ON'] and 'ON' in EAR_MODES, ear_modes
# The INT0 mix input: written only by the defaults and by handset-stereo, volume before mux.
mix, cur = [], None
for l in text.split('\n'):
    m = PATH_OPEN.match(l)
    if m and cur is None:
        cur = m.group(1)
    elif PATH_CLOSE.match(l):
        cur = None
    mc = CTL.match(l)
    if mc and mc.group(2) in (MIX_MUX, MIX_VOL):
        mix.append((cur, mc.group(2), mc.group(4)))
assert mix == [(None, MIX_MUX, 'ZERO'), (None, MIX_VOL, MIX_VOL_MIN),
               (STEREO_DEV, MIX_VOL, MIX_VOL_MIN), (STEREO_DEV, MIX_MUX, 'RX0')], mix
open(out + '/mixer_paths_idp.xml', 'w', encoding='utf-8', newline='\n').write(text)

# ------------------------------------- mixer paths of the boots with the ACDB
# The file above minus the capture gain of the three microphone paths: two <ctl> lines in each
# and the note of amic2. The only other change is the gain of the earpiece in the 'handset'
# path, the one of stock, with its two notes. Nothing else may differ, so that loading the
# wrong one of the two can only move the capture level and the level of the earpiece (at most
# to the gain of stock), never another output.
plain = text.splitlines(True)
mic_gain = {'amic1': (MIC_GAIN % '1').splitlines(True),
            'amic2': (MIC_GAIN % '2').splitlines(True),
            'amic4': (MIC_GAIN % '3').splitlines(True)}
ear_swap = {EAR_NOTE_HANDSET: EAR_NOTE_HANDSET_ACDB,
            EAR_GAIN_NOTE: EAR_GAIN_NOTE_ACDB,
            EAR_GAIN_LINE % EAR_GAIN_HANDSET: EAR_GAIN_LINE % EAR_GAIN_HANDSET_ACDB}
acdb, dropped, swapped, cur = [], [], [], None
for l in plain:
    m = PATH_OPEN.match(l)
    if m and cur is None:
        cur = m.group(1)
    elif PATH_CLOSE.match(l):
        cur = None
    if cur in mic_gain and (l in mic_gain[cur] or l == MIC_GAIN_NOTE):
        dropped.append(l)
        continue
    if cur == 'handset' and l in ear_swap:
        swapped.append(l)
        l = ear_swap[l]
    acdb.append(l)
want = sorted(sum(mic_gain.values(), []) + [MIC_GAIN_NOTE])
assert len(want) == 7 and sorted(dropped) == want, dropped
assert sum(1 for l in dropped if CTL.match(l)) == 6
assert sorted(swapped) == sorted(ear_swap), swapped
# As multisets of lines: plain minus ACDB is those seven lines and the three of the earpiece,
# ACDB minus plain is the three of the earpiece of the ACDB file.
rest = list(plain)
extra = []
for l in acdb:
    if l in rest:
        rest.remove(l)
    else:
        extra.append(l)
assert sorted(rest) == sorted(want + list(ear_swap)), rest
assert sorted(extra) == sorted(ear_swap.values()), extra
assert sum(1 for l in extra if CTL.match(l)) == 1
# No gain is left in the microphone paths, and the default values are the idle ones.
cur = None
for l in acdb:
    m = PATH_OPEN.match(l)
    if m and cur is None:
        cur = m.group(1)
    elif PATH_CLOSE.match(l):
        cur = None
    mc = CTL.match(l)
    if mc and re.match(r'^ADC\d Volume$', mc.group(2)):
        assert cur not in mic_gain and (cur is not None or mc.group(4) == MIC_ADC_IDLE), l
    if mc and re.match(r'^TX_DEC\d Volume$', mc.group(2)):
        assert cur not in mic_gain and (cur is not None or mc.group(4) == MIC_DEC_IDLE), l
text_acdb = ''.join(acdb)
for l in acdb:
    mc = CTL.match(l)
    assert not (mc and re.match(r'^(RX_COMP\d|HPH[LR]_COMP) Switch$', mc.group(2))
                and mc.group(4) != '0'), l
assert re.findall(r'^[ \t]*<ctl name="EAR PA GAIN" value="([^"]*)"', text_acdb, re.M) == [
    EAR_GAIN_DEFAULT, EAR_GAIN_HANDSET_ACDB, EAR_GAIN_STEREO]
assert re.findall(r'^[ \t]*<ctl name="RX_EAR Mode" value="([^"]*)"', text_acdb, re.M) == ear_modes
head_acdb = '''<!-- OpenUI, tucana: GENERATED from configs/msmsteppe/mixer_paths_idp.xml of the audio HAL of
     CLO by configs/audio/tools/gen_audio_xml.py; change the generator, not this file. Every
     line that differs from CLO carries a "tucana" note.
     This is the file of the boots that load the ADSP calibration: mixer_paths_idp.xml without
     the capture gain of the microphone paths (amic1, amic2, amic4), which the calibration
     brings, and with the gain of stock for the earpiece in the "handset" path. Nothing else
     differs between the two files. -->
'''
assert text_acdb.count(head) == 1
text_acdb = text_acdb.replace(head, head_acdb, 1)
open(out + '/mixer_paths_idp_acdb.xml', 'w', encoding='utf-8', newline='\n').write(text_acdb)

# ------------------------------------------------------------ platform info
HANDSETS = ('SND_DEVICE_OUT_HANDSET', 'SND_DEVICE_OUT_VOICE_HANDSET',
            'SND_DEVICE_OUT_VOICE_TTY_HCO_HANDSET', 'SND_DEVICE_OUT_ANC_HANDSET')
# The ACDB device of the speaker is the one of stock. Tutu_Speaker_cal.acdb has both the
# 15 of CLO (the stereo speakers of the IDP) and the 10011 of stock ("SPKR_PHONE_SPKR_TUTU_MONO"):
# only the second one was tuned for this speaker. The other ids stay as in CLO until their
# devices are brought up.
ACDB_FROM_STOCK = ('SND_DEVICE_OUT_SPEAKER', 'SND_DEVICE_OUT_SPEAKER_REVERSE')
# Devices that the file of CLO leaves at the default of the HAL and stock gives an id of its
# own: wired and USB headphones and A2DP (10012), the headset microphone (10008) and the USB
# headset microphone (10009). Added at the end of the list with the id read from stock.
ACDB_MORE_FROM_STOCK = ('SND_DEVICE_IN_USB_HEADSET_MIC', 'SND_DEVICE_IN_HEADSET_MIC',
                        'SND_DEVICE_OUT_HEADPHONES', 'SND_DEVICE_OUT_HEADPHONES_44_1',
                        'SND_DEVICE_OUT_USB_HEADSET', 'SND_DEVICE_OUT_BT_A2DP',
                        'SND_DEVICE_OUT_USB_HEADPHONES')
ACDB_END = re.compile(r'^(\s*)</acdb_ids>\s*$')
ACDB = re.compile(r'^(\s*)<device name="([^"]*)" acdb_id="(\d+)"\s*/>\s*$')
stock_acdb = {}
for l in open(stock + '/audio_platform_info_intcodec.xml', encoding='utf-8', errors='replace'):
    m = ACDB.match(l)
    if m:
        stock_acdb[m.group(2)] = m.group(3)
# Capture: one microphone per stream for now, so that the HAL never picks one of the
# multi-microphone devices (their paths are still the digital ones of the IDP). And the capture
# devices that CLO leaves on the default back end of the HAL (SLIMBUS_0_TX) get the real one.
MORE_TX_AFTER = 'SND_DEVICE_IN_HEADSET_MIC_FLUENCE'
MORE_TX = ('SND_DEVICE_IN_HEADSET_MIC_AEC', 'SND_DEVICE_IN_VOICE_REC_MIC_AEC',
           'SND_DEVICE_IN_VOICE_REC_MIC_AEC_NS', 'SND_DEVICE_IN_VOICE_REC_HEADSET_MIC')
# Stereo with the speaker: the combination and its earpiece leg, which takes the back end of the
# handset. The HAL must know both names before this file is installed.
MORE_RX_AFTER = 'SND_DEVICE_OUT_SPEAKER_AND_ANC_HEADSET'
MORE_RX = (('SND_DEVICE_OUT_SPEAKER_AND_HANDSET_STEREO', STEREO_COMBO, 'PRI_MI2S_RX-and-RX_CDC_DMA_RX_0'),
           ('SND_DEVICE_OUT_HANDSET_STEREO', 'handset', 'RX_CDC_DMA_RX_0'))
n_rx = 0
n_mic = 0
n_acdb = 0
n_more = 0
clo_acdb = set()
res = []
for l in open(clo + '/audio_platform_info_intcodec.xml', encoding='utf-8'):
    m = ACDB_END.match(l)
    if m:
        for d in ACDB_MORE_FROM_STOCK:
            assert d not in clo_acdb, d
            res.append('%s    <device name="%s" acdb_id="%s"/> <!-- tucana: as in stock; not in CLO -->\n'
                       % (m.group(1), d, stock_acdb[d]))
            n_more += 1
    m = ACDB.match(l)
    if m:
        clo_acdb.add(m.group(2))
    if m and m.group(2) in ACDB_FROM_STOCK:
        l = '%s<device name="%s" acdb_id="%s"/> <!-- tucana: as in stock; CLO has %s -->\n' % (
            m.group(1), m.group(2), stock_acdb[m.group(2)], m.group(3))
        n_acdb += 1
    if 'name="USECASE_AUDIO_SPKR_CALIB_RX"' in l:
        l = l.rstrip().replace('id="35"', 'id="39"') + ' <!-- tucana: Primary MI2S_RX Hostless -->\n'
    if 'name="USECASE_AUDIO_SPKR_CALIB_TX"' in l:
        l = l.rstrip().replace('id="39"', 'id="40"') + ' <!-- tucana: Primary MI2S_TX Hostless -->\n'
    m = re.match(r'^(\s*)<device name="([^"]*)"(.*)interface="([^"]*)"\s*/>\s*$', l)
    if m and 'WSA_CDC_DMA_RX_0' in m.group(4):
        if m.group(2) in HANDSETS:
            l = '%s<device name="%s" backend="handset" interface="RX_CDC_DMA_RX_0"/>\n' % (m.group(1), m.group(2))
        else:
            l = l.replace('WSA_CDC_DMA_RX_0', 'PRI_MI2S_RX')
    elif m and m.group(2) == 'SND_DEVICE_IN_CAPTURE_VI_FEEDBACK' and 'WSA_CDC_DMA_TX_0' in m.group(4):
        l = l.rstrip().replace('WSA_CDC_DMA_TX_0', 'PRI_MI2S_TX') + ' <!-- tucana: TFA9874 VI feedback -->\n'
    if 'key="input_mic_max_count"' in l:
        assert 'value="4"' in l
        l = l.rstrip().replace('value="4"', 'value="1"') + ' <!-- tucana: CLO has 4 -->\n'
        n_mic += 1
    res.append(l)
    if m and m.group(2) == MORE_TX_AFTER:
        for d in MORE_TX:
            res.append('%s<device name="%s" interface="TX_CDC_DMA_TX_3"/> <!-- tucana: not in CLO -->\n'
                       % (m.group(1), d))
        n_mic += 1
    if m and m.group(2) == MORE_RX_AFTER:
        for d, b, i in MORE_RX:
            res.append('%s<device name="%s" backend="%s" interface="%s"/> <!-- tucana: not in CLO -->\n'
                       % (m.group(1), d, b, i))
        n_rx += 1
assert n_rx == 1, n_rx
for d, _, _ in MORE_RX:
    assert sum(1 for l in res if '"%s"' % d in l) == 1, d
assert n_acdb == len(ACDB_FROM_STOCK), n_acdb
assert n_more == len(ACDB_MORE_FROM_STOCK), n_more
assert n_mic == 2, n_mic
text = ''.join(res)
note = '''    <!-- OpenUI, tucana: GENERATED from configs/msmsteppe/audio_platform_info_intcodec.xml of
         the audio HAL of CLO by configs/audio/tools/gen_audio_xml.py. Differences: the speaker
         devices use the back end PRI_MI2S_RX (TFA9874) instead of WSA_CDC_DMA_RX_0, and the
         handset devices use backend "handset" on RX_CDC_DMA_RX_0 (earpiece on the wcd937x), both
         as in stock. Capture: input_mic_max_count is 1 (one microphone per stream for now) and
         four more capture devices are named on TX_CDC_DMA_TX_3. Two devices that CLO does not
         have, for the optional stereo with the speaker: SND_DEVICE_OUT_SPEAKER_AND_HANDSET_STEREO
         and its earpiece leg SND_DEVICE_OUT_HANDSET_STEREO (backend "handset").
         ACDB ids: SND_DEVICE_OUT_SPEAKER and _REVERSE take the 10011 of
         stock. The headphones, USB headset and A2DP devices (10012), the headset microphone
         (10008) and the USB headset microphone (10009) take the ids of stock too, at the end
         of acdb_ids. The rest are still the ones of CLO, to be reviewed device by device. The
         id only matters with persist.vendor.openui.audio_acdb=1: without the loader nobody
         has calibration for any id.
         Ultrasound proximity, kept for later (stock has these two devices; the HAL of CLO does
         not know them yet, so they stay as a note and are not deleted):
           device name="SND_DEVICE_OUT_ULTRASOUND" backend="handset" interface="RX_CDC_DMA_RX_0"
           device name="SND_DEVICE_IN_ULTRASOUND" interface="TX_CDC_DMA_TX_4" -->
'''
key = '    <backend_names>\n'
assert text.count(key) == 1
text = text.replace(key, note + key)
open(out + '/audio_platform_info_intcodec.xml', 'w', encoding='utf-8', newline='\n').write(text)
print('ok')
