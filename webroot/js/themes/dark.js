import { setDarkNav } from './darkNavbar.js'

const rootCss = document.querySelector(':root')

export function setDark(chooseSet) {
  rootCss.style.setProperty('--background', '#141414')
  rootCss.style.setProperty('--font', '#ffffff')
  rootCss.style.setProperty('--desc', '#c9c9c9')
  rootCss.style.setProperty('--dim', '#1c1c1c')
  rootCss.style.setProperty('--icon', '#494949')
  rootCss.style.setProperty('--icon-bc', '#292929')
  rootCss.style.setProperty('--desktop-navbar', '#252525')
  rootCss.style.setProperty('--button-enabled', '#535353')
  rootCss.style.setProperty('--icon-filter', 'invert(1)')
  rootCss.style.setProperty('--desktop-navicon', '#3a3a3a')
  rootCss.style.setProperty('--button', 'var(--background)')

  rootCss.style.setProperty('--accent', '#ff5a63')
  rootCss.style.setProperty('--accent-2', '#ffa35c')
  rootCss.style.setProperty('--accent-soft', 'rgba(255,90,99,.14)')
  rootCss.style.setProperty('--surface', '#1b1b1d')
  rootCss.style.setProperty('--surface-2', '#242427')
  rootCss.style.setProperty('--line', 'rgba(255,255,255,.07)')
  rootCss.style.setProperty('--nav-bg', 'rgba(22,22,24,.78)')
  rootCss.style.setProperty('--shadow', '0 14px 34px rgba(0,0,0,.45)')
  if (chooseSet) setData('dark')
  setDarkNav()
}

function setData(mode) {
  localStorage.setItem('/ReZygisk/theme', mode)

  return mode
}