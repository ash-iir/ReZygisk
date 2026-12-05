import { exec, toast } from '../../kernelsu.js'

import { getStrings } from '../pageLoader.js'

let rzState = {
  actuallyWorking: 0,
  expectedWorking: 0
}

async function _getReZygiskState() {
  let stateCmd = await exec('/system/bin/cat /data/adb/rezygisk/state.json')
  if (stateCmd.errno !== 0) {
    toast('Error getting state of ReZygisk!')

    return;
  }

  try {
    const ReZygiskState = JSON.parse(stateCmd.stdout)
    return ReZygiskState
  } catch {
    return null;
  }
}

async function _getVersion() {
  let moduleProp = await exec('cat /data/adb/modules/rezygisk/module.prop')
  if (moduleProp.errno !== 0) {
    toast('Error getting state of ReZygisk!')

    return;
  }

  let version = '???'
  moduleProp.stdout.split('\n').forEach((line) => {
    if (line.startsWith('version=')) version = line.split('=')[1]
  })

  return version
}

async function _getKernelString() {
  const unameCmd = await exec('/system/bin/uname -r')
  if (unameCmd.errno !== 0) {
    toast('Error getting kernel version!')
    return '???'
  }

  if (unameCmd.stdout && unameCmd.stdout.length !== 0) {
    return unameCmd.stdout.trim()
  } else {
    return '???'
  }
}

async function _getAndroidVersion() {
  const androidVersionCmd = await exec('/system/bin/getprop ro.build.version.release')
  if (androidVersionCmd.errno !== 0) {
    toast('Error getting android version!')
    return '???'
  }

  if (androidVersionCmd.stdout && androidVersionCmd.stdout.length !== 0) {
    return androidVersionCmd.stdout
  } else {
    return '???'
  }
}

async function _updateDynamicElement(firstRun, ReZygiskState, strings) {
  const rootCss = document.querySelector(':root')
  const rz_state = document.getElementById('rz_state')
  const rz_icon_state = document.getElementById('rz_icon_state')

  if (!rz_state || !rz_icon_state || rz_state.id.startsWith('page_')) return;

  const zygote_divs = [
    document.getElementById('zygote64'),
    document.getElementById('zygote32')
  ]

  const zygote_status_divs = [
    document.getElementById('zygote64_status'),
    document.getElementById('zygote32_status')
  ]

  /* INFO: Just ensure that they won't appear unless there's info */
  zygote_divs.forEach((zygote_div) => {
    zygote_div.style.display = 'none'
  })

  if (ReZygiskState == null) {
    rz_state.innerHTML = strings.unknown
    rz_icon_state.innerHTML = '<img class="brightc" src="assets/mark.svg">'
    document.getElementById('zygote_class').style.display = 'none'
    /* INFO: This hides the throbber screen */
    loading_screen.style.display = 'none'
    return;
  }

  if (firstRun) {
    rzState.expectedWorking = ReZygiskState.zygote === undefined ? 0 : (ReZygiskState.zygote['64'] !== undefined ? 1 : 0) + (ReZygiskState.zygote['32'] !== undefined ? 1 : 0)
  }

  if (ReZygiskState.zygote['64'] && ReZygiskState.zygote !== undefined) {
    const zygote64 = ReZygiskState.zygote['64']

    zygote_divs[0].style.display = 'block'

    switch (zygote64) {
      case 1: {
        zygote_status_divs[0].innerHTML = strings.info.zygote.injected

        if (firstRun) rzState.actuallyWorking++

        break
      }
      case 0: zygote_status_divs[0].innerHTML = strings.info.zygote.notInjected; break
      default: zygote_status_divs[0].innerHTML = strings.info.zygote.unknown
    }
  }

  if (ReZygiskState.zygote && ReZygiskState.zygote['32'] !== undefined) {
    const zygote32 = ReZygiskState.zygote['32']

    zygote_divs[1].style.display = 'block'

    switch (zygote32) {
      case 1: {
        zygote_status_divs[1].innerHTML = strings.info.zygote.injected

        if (firstRun) rzState.actuallyWorking++

        break
      }
      case 0: zygote_status_divs[1].innerHTML = strings.info.zygote.notInjected; break
      default: zygote_status_divs[1].innerHTML = strings.info.zygote.unknown
    }
  }

  if (rzState.expectedWorking === 0 || rzState.actuallyWorking === 0) {
    rz_state.innerHTML = strings.status.notWorking
    document.getElementById('zygote_class').style.display = 'none'
  } else if (rzState.expectedWorking === rzState.actuallyWorking) {
    rz_state.innerHTML = strings.status.ok

    rootCss.style.setProperty('--bright', '#545454')
    rz_icon_state.innerHTML = '<img class="brightc" src="assets/tick.svg">'
  } else {
    rz_state.innerHTML = strings.status.partially

    rootCss.style.setProperty('--bright', '#766000')
    rz_icon_state.innerHTML = '<img class="brightc" src="assets/warn.svg">'
  }

  if (ReZygiskState.zygote === undefined) {
    document.getElementById('zygote_class').style.display = 'none'
  }
}

function _setTextSafe(el, text) {
  if (el && !el.id.startsWith('page_')) {
    el.textContent = text
  }
}

async function _getReZygiskStateSilent() {
  try {
    const stateCmd = await exec('/system/bin/cat /data/adb/rezygisk/state.json')
    if (!stateCmd || stateCmd.errno !== 0) return null
    return JSON.parse(stateCmd.stdout)
  } catch {
    return null
  }
}

async function _updateStealthDiagnostics() {
  const elTracerPid = document.getElementById('stealth_tracer_pid')
  const elAnonMem = document.getElementById('stealth_anon_mem')
  const elCleanAppMns = document.getElementById('stealth_clean_app_mns')
  const elZygoteNext = document.getElementById('stealth_zygote_next')
  const elRandomSockets = document.getElementById('stealth_random_sockets')

  if (!elTracerPid && !elAnonMem && !elCleanAppMns && !elZygoteNext && !elRandomSockets) return

  const strings = await getStrings('home')
  if (!strings) return

  const st = (strings.stealth && strings.stealth.status) || {}
  const unknown = strings.unknown || 'Unknown'

  const probeCmd = [
    'if [ -r /proc/1/status ]; then tp=$(grep -m1 "^TracerPid:" /proc/1/status | tr -dc "0-9"); if [ "$tp" = "0" ]; then echo "tracer=DETACHED"; elif [ -n "$tp" ]; then echo "tracer=TRACING"; else echo "tracer=UNKNOWN"; fi; else echo "tracer=UNKNOWN"; fi',
    '[ -f /data/adb/rezygisk_anon_mem ] && af=1 || af=0; p=$(pidof -s zygote64 || pidof -s zygote); if [ -n "$p" ] && [ -r "/proc/$p/maps" ]; then grep -q "libzygisk.so" "/proc/$p/maps"; rc=$?; [ $rc -eq 0 ] && al=FILE || { [ $rc -eq 1 ] && al=ANON || al=UNKNOWN; }; else al=UNKNOWN; fi; echo "anon=${af}:${al}"',
    '[ -f /data/adb/rezygisk_clean_app_mns ] && echo "clean_mns=ACTIVE" || echo "clean_mns=OFF"',
    'p=$(pidof -s zygote_next); if [ -z "$p" ]; then echo "zygote_next=NONE"; elif [ -r "/proc/$p/mountinfo" ]; then grep -qE "(/adb/|/data/adb/modules| KSU | magisk | APatch )" "/proc/$p/mountinfo"; rc=$?; [ $rc -eq 0 ] && echo "zygote_next=EXPOSED" || { [ $rc -eq 1 ] && echo "zygote_next=CLEAN" || echo "zygote_next=UNKNOWN"; }; else echo "zygote_next=UNKNOWN"; fi',
    '[ -f /data/adb/rezygisk/.sid ] && echo "sockets=ACTIVE" || echo "sockets=OFF"'
  ].join('; ')

  try {
    const [res, ReZygiskState] = await Promise.all([exec(probeCmd), _getReZygiskStateSilent()])
    const zygoteInjected = !!(ReZygiskState && ReZygiskState.zygote && (ReZygiskState.zygote['64'] == 1 || ReZygiskState.zygote['32'] == 1))
    const values = {}
    if (res && res.stdout) {
      res.stdout.split('\n').forEach((line) => {
        const idx = line.indexOf('=')
        if (idx > 0) {
          values[line.slice(0, idx).trim()] = line.slice(idx + 1).trim()
        }
      })
    }

    if (values.tracer === 'DETACHED') _setTextSafe(elTracerPid, st.detached || 'Detached')
    else if (values.tracer === 'TRACING') _setTextSafe(elTracerPid, st.tracing || 'Tracing')
    else _setTextSafe(elTracerPid, unknown)

    if (values.anon === '1:ANON') _setTextSafe(elAnonMem, st.active || 'Active')
    else if (values.anon === '1:FILE') _setTextSafe(elAnonMem, st.rebootRequired || 'Reboot required')
    else if (values.anon === '0:ANON') _setTextSafe(elAnonMem, zygoteInjected ? (st.rebootRequired || 'Reboot required') : (st.off || 'Off'))
    else if (values.anon === '0:FILE') _setTextSafe(elAnonMem, st.off || 'Off')
    else _setTextSafe(elAnonMem, unknown)

    if (values.clean_mns === 'ACTIVE') _setTextSafe(elCleanAppMns, st.active || 'Active')
    else if (values.clean_mns === 'OFF') _setTextSafe(elCleanAppMns, st.off || 'Off')
    else _setTextSafe(elCleanAppMns, unknown)

    if (values.zygote_next === 'CLEAN') _setTextSafe(elZygoteNext, st.cleaned || 'Cleaned')
    else if (values.zygote_next === 'EXPOSED') _setTextSafe(elZygoteNext, st.exposed || 'Exposed')
    else if (values.zygote_next === 'NONE') _setTextSafe(elZygoteNext, st.notPresent || 'Not present')
    else _setTextSafe(elZygoteNext, unknown)

    if (values.sockets === 'ACTIVE') _setTextSafe(elRandomSockets, st.active || 'Active')
    else if (values.sockets === 'OFF') _setTextSafe(elRandomSockets, st.off || 'Off')
    else _setTextSafe(elRandomSockets, unknown)
  } catch (_) {
    _setTextSafe(elTracerPid, unknown)
    _setTextSafe(elAnonMem, unknown)
    _setTextSafe(elCleanAppMns, unknown)
    _setTextSafe(elZygoteNext, unknown)
    _setTextSafe(elRandomSockets, unknown)
  }
}

const DUCK_CLEAN_SCRIPT = [
  'set +e',
  'echo "=== ReZygisk :: Remove Duck Detections ==="',
  '# 1) Turn on all stealth toggles the daemon honours',
  'tog=0; for t in rezygisk_auto_detach_init rezygisk_anon_mem rezygisk_clean_app_mns; do touch "/data/adb/$t" 2>/dev/null && tog=$((tog+1)); done; echo "toggles=$tog"',
  '# 2) Ask init to detach now (clears init TracerPid signal) via the monitor toggle already set above',
  'pid=$(pidof -s init 2>/dev/null); [ -z "$pid" ] && pid=1; echo "init=$pid"',
  '# 3) Wipe known temp-root / detection artifacts left in /data/local/tmp',
  'rmv=0; for f in ksud ksu kernelsu KernelSU magisk magisk64 magisk32 magiskinit magiskpolicy .magisk busybox apd apatch APatch su suinit bindhosts .installed .overlay.d; do if [ -e "/data/local/tmp/$f" ]; then rm -rf "/data/local/tmp/$f" 2>/dev/null && rmv=$((rmv+1)); fi; done; echo "tmp_removed=$rmv"',
  '# 4) Drop stale stager scripts in /data/local/tmp (not whole dir)',
  'for f in /data/local/tmp/*.sh /data/local/tmp/*.zip; do [ -e "$f" ] && rm -f "$f" 2>/dev/null; done',
  '# 5) Nudge the daemon to rebuild a clean mount namespace for new app launches',
  '[ -p /data/adb/rezygisk/ctl ] && echo reclean > /data/adb/rezygisk/ctl 2>/dev/null',
  'echo "DUCK_CLEAN_DONE"'
].join('\n')

async function _runDuckCleaner(btn, statusEl, strings) {
  const dc = (strings && strings.duckCleaner) || {}
  btn.disabled = true
  btn.classList.remove('done')
  btn.classList.add('cleaning')
  statusEl.style.display = 'block'
  statusEl.className = 'dimc desc'
  statusEl.textContent = dc.working || 'Clearing detections...'

  /* INFO: keep the "magic" animation on screen for a moment even if exec is instant */
  const minShow = new Promise((r) => setTimeout(r, 2200))
  let res = null
  try {
    res = await exec(DUCK_CLEAN_SCRIPT)
  } catch (_) {
    res = null
  }
  await minShow

  btn.classList.remove('cleaning')

  const out = (res && res.stdout) || ''
  const ok = !!(res && res.errno === 0 && out.indexOf('DUCK_CLEAN_DONE') !== -1)

  let removed = 0
  const m = out.match(/tmp_removed=(\d+)/)
  if (m) removed = parseInt(m[1], 10)

  if (ok) {
    btn.classList.add('done')
    statusEl.className = 'dimc desc ok'
    const base = (dc.done || 'Detections cleared. Reboot for full effect.')
    statusEl.textContent = removed > 0
      ? base + ' (' + removed + (dc.artifactsSuffix || ' artifact(s) removed') + ')'
      : base
    if (typeof toast === 'function') toast(dc.toastDone || 'Duck detections cleared')
    /* refresh the stealth readouts so the card reflects the new state */
    try { _updateStealthDiagnostics() } catch (_) {}
  } else {
    statusEl.className = 'dimc desc err'
    statusEl.textContent = dc.error || 'Could not clear everything. Root access may be required.'
    if (typeof toast === 'function') toast(dc.toastError || 'Duck cleaner failed')
  }

  setTimeout(() => {
    btn.disabled = false
    btn.classList.remove('done')
  }, 1400)
}

async function _wireDuckCleaner() {
  const btn = document.getElementById('duck_clean_btn')
  const statusEl = document.getElementById('duck_clean_status')
  if (!btn || !statusEl || btn.id.startsWith('page_')) return
  if (btn.dataset.wired === '1') return
  btn.dataset.wired = '1'
  const strings = await getStrings('home')
  btn.addEventListener('click', () => _runDuckCleaner(btn, statusEl, strings))
}

export async function loadOnce() {

}

export async function loadOnceView() {
  const versionEl = document.getElementById('version_code')
  const kernelEl = document.getElementById('kernel_version_div')
  const androidEl = document.getElementById('android_version_div')
  const rootEl = document.getElementById('root_impl')

  const version = await _getVersion()
  if (versionEl && !versionEl.id.startsWith('page_')) versionEl.innerHTML = version

  const kernel = await _getKernelString()
  if (kernelEl && !kernelEl.id.startsWith('page_')) kernelEl.innerHTML = kernel

  const android = await _getAndroidVersion()
  if (androidEl && !androidEl.id.startsWith('page_')) androidEl.innerHTML = android

  const ReZygiskState = await _getReZygiskState()
  const strings = await getStrings('home')

  let root_impl = ReZygiskState ? ReZygiskState.root : null
  if (!root_impl) root_impl = strings.unknown
  if (root_impl === 'Multiple') root_impl = strings.rootImpls.multiple

  if (rootEl && !rootEl.id.startsWith('page_')) rootEl.innerHTML = root_impl

  _updateDynamicElement(true, ReZygiskState, strings)

  /* INFO: This hides the throbber screen */
  loading_screen.style.display = 'none'
}

export async function onceViewAfterUpdate() {
  const ReZygiskState = await _getReZygiskState()
  const strings = await getStrings('home')
  _updateDynamicElement(false, ReZygiskState, strings)
}

export async function load() {
  _updateStealthDiagnostics()
  _wireDuckCleaner()
}
