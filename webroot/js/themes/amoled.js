import { setDarkNav } from './darkNavbar.js'

const rootCss = document.querySelector(':root')

export function setAmoled(chooseSet) {
  rootCss.style.setProperty('--background', '#000000')
  rootCss.style.setProperty('--font', '#d9d9d9')
  rootCss.style.setProperty('--desc', '#a9a9a9')
  rootCss.style.setProperty('--dim', '#0e0e0eff')
  rootCss.style.setProperty('--icon', '#292929ff')
  rootCss.style.setProperty('--icon-bc', '#202020ff')
  rootCss.style.setProperty('--desktop-navbar', '#161616ff')
  rootCss.style.setProperty('--desktop-navicon', '#242424ff')
  rootCss.style.setProperty('--icon-filter', 'invert(1)')
  rootCss.style.setProperty('--button', 'var(--background)')

  rootCss.style.setProperty('--accent', '#ff5a63')
  rootCss.style.setProperty('--accent-2', '#ffa35c')
  rootCss.style.setProperty('--accent-soft', 'rgba(255,90,99,.12)')
  rootCss.style.setProperty('--surface', '#0b0b0c')
  rootCss.style.setProperty('--surface-2', '#131315')
  rootCss.style.setProperty('--line', 'rgba(255,255,255,.06)')
  rootCss.style.setProperty('--nav-bg', 'rgba(8,8,9,.8)')
  rootCss.style.setProperty('--shadow', '0 18px 40px rgba(0,0,0,.7)')
  if (chooseSet) setData('amoled')
  setDarkNav()
}

function setData(mode) {
  localStorage.setItem('/ReZygisk/theme', mode)

  return mode
}