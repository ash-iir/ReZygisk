import { setLightNav } from './lightNavbar.js'

const rootCss = document.querySelector(':root')


export function setLight(chooseSet) {
  rootCss.style.setProperty('--background', '#f2f2f2')
  rootCss.style.setProperty('--font', '#222222ff')
  rootCss.style.setProperty('--desc', '#535353ff')
  rootCss.style.setProperty('--dim', '#e0e0e0')
  rootCss.style.setProperty('--icon', '#acacac')
  rootCss.style.setProperty('--desktop-navbar', '#fefefe')
  rootCss.style.setProperty('--icon-filter', 'invert(0.3)')
  rootCss.style.setProperty('--desktop-navicon', '#eeeeee')
  rootCss.style.setProperty('--button-enabled', '#eeeeee')
  rootCss.style.setProperty('--icon-bc', '#c9c9c9')
  rootCss.style.setProperty('--button', '#b3b3b3')

  rootCss.style.setProperty('--accent', '#e11d48')
  rootCss.style.setProperty('--accent-2', '#f97316')
  rootCss.style.setProperty('--accent-soft', 'rgba(225,29,72,.1)')
  rootCss.style.setProperty('--surface', '#ffffff')
  rootCss.style.setProperty('--surface-2', '#f6f6f8')
  rootCss.style.setProperty('--line', 'rgba(0,0,0,.07)')
  rootCss.style.setProperty('--nav-bg', 'rgba(255,255,255,.78)')
  rootCss.style.setProperty('--shadow', '0 14px 30px rgba(20,20,30,.12)')
  if (chooseSet) setData('light')

  setLightNav()
}

function setData(mode) {
  localStorage.setItem('/ReZygisk/theme', mode)

  return mode
}
