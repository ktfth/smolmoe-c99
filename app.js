const $ = (selector) => document.querySelector(selector)
const all = (selector) => Array.from(document.querySelectorAll(selector))
const root = document.documentElement
$('#theme').onclick = () => {
  root.dataset.theme = root.dataset.theme === 'light' ? 'dark' : 'light'
  try {
    localStorage.theme = root.dataset.theme
  } catch {}
}
const menu = $('#menu'),
  sidebar = $('#sidebar')
function toggle(open) {
  document.body.classList.toggle('open', open)
  menu.setAttribute('aria-expanded', String(open))
  if (open) showActive()
}
menu.onclick = () => toggle(!document.body.classList.contains('open'))
$('.overlay').onclick = () => toggle(false)
sidebar.onclick = () => toggle(false)
function showActive() {
  const a = $('[aria-current]')
  if (a && a.offsetTop > sidebar.clientHeight - 65) sidebar.scrollTop = a.offsetTop - sidebar.clientHeight / 2
}
showActive()
matchMedia('(max-width:960px)').onchange = () => toggle(false)
let timer
for (const btn of all('.copy'))
  btn.onclick = async () => {
    const code = btn.nextElementSibling.querySelector('code')
    try {
      await navigator.clipboard.writeText(code.textContent)
      btn.classList.add('done')
      setTimeout(() => btn.classList.remove('done'), 1800)
      $('#toast').textContent = 'Código copiado'
    } catch {
      getSelection().selectAllChildren(code)
      $('#toast').textContent = 'Texto selecionado. Use Ctrl+C ou ⌘C.'
    }
    clearTimeout(timer)
    timer = setTimeout(() => ($('#toast').textContent = ''), 2000)
  }
const tabs = all('[role=tab]')
function select(tab) {
  tabs.forEach((t) => {
    t.tabIndex = t === tab ? 0 : -1
    t.setAttribute('aria-selected', String(t === tab))
    document.getElementById(t.getAttribute('aria-controls')).hidden = t !== tab
  })
}
if (tabs.length) select(tabs[0])
tabs.forEach((tab, i) => {
  tab.onclick = () => select(tab)
  tab.onkeydown = (e) => {
    if (!['ArrowRight', 'ArrowLeft'].includes(e.key)) return
    e.preventDefault()
    const next = tabs[(i + (e.key === 'ArrowRight' ? 1 : -1) + tabs.length) % tabs.length]
    next.focus()
    select(next)
  }
})
const heads = all('.prose h2'),
  links = all('aside a:not(.top)')
if (heads.length) {
  let current = -1
  function track() {
    const index = Math.max(
      0,
      heads.findLastIndex((h) => h.getBoundingClientRect().top < 130),
    )
    if (index === current) return
    current = index
    links.forEach((a, i) => a.classList.toggle('on', index === i))
    const link = links[index]
    if (link) {
      const nav = link.parentNode
      if (
        link.offsetTop < nav.scrollTop ||
        link.offsetTop + link.offsetHeight > nav.scrollTop + nav.clientHeight
      )
        nav.scrollTop = link.offsetTop - nav.clientHeight / 2
    }
  }
  window.addEventListener('scroll', track, { passive: true })
  track()
}
function reveal() {
  if (location.hash.startsWith('#faq-')) {
    const target = document.getElementById(location.hash.slice(1))
    if (target) target.open = true
  }
}
window.addEventListener('hashchange', reveal)
reveal()

const dialog = $('dialog'),
  field = $('.entry input'),
  hits = $('#hits')
const fold = (s) => s.normalize('NFD').replace(/\p{M}/gu, '').toLowerCase()
let index,
  selected = 0
function message(text) {
  const p = document.createElement('p')
  p.textContent = text
  hits.replaceChildren(p)
}
async function openSearch() {
  toggle(false)
  if (!dialog.open) dialog.showModal()
  field.focus()
  field.select()
  if (!index) {
    message('Carregando a busca…')
    try {
      const response = await fetch('/search.json')
      index = (await response.json()).map(([url, title, group, text]) => ({
        url,
        title,
        group,
        text,
        name: fold(title),
        body: fold(text),
      }))
    } catch {
      return message('Não foi possível abrir a busca. Feche e tente novamente.')
    }
  }
  results()
}
function choose(i, scroll = false) {
  if (!hits.querySelector('a')) return
  selected = (i + hits.children.length) % hits.children.length
  for (const [n, a] of Array.from(hits.children).entries()) a.classList.toggle('active', n === selected)
  if (scroll) hits.children[selected].scrollIntoView({ block: 'nearest' })
}
function results() {
  if (!index) return
  const query = fold(field.value.trim())
  const words = query.split(/\s+/)
  const matches = query
    ? index
        .filter((r) => words.every((w) => r.name.includes(w) || r.body.includes(w)))
        .map((r) => {
          let score = r.name === query ? 100 : r.name.startsWith(query) ? 50 : r.name.includes(query) ? 32 : 0
          if (query.startsWith('--') && r.url.startsWith('/cli/')) score += 44
          if (/^q[58]$/.test(query) && r.url.startsWith('/modelos/') && r.name.includes(query)) score += 40
          score += words.reduce((n, w) => n + (r.name.includes(w) ? 10 : r.body.includes(w) ? 1 : 0), 0)
          return { ...r, score: score + (r.url.includes('#') ? 0 : 3) }
        })
        .sort((a, b) => b.score - a.score)
        .slice(0, 12)
    : index.filter((r) => !r.url.includes('#')).slice(1, 8)
  hits.replaceChildren()
  if (!matches.length) return message('Nenhuma seção encontrada. Tente outro termo.')
  for (const [i, r] of matches.entries()) {
    const a = document.createElement('a'),
      detail = document.createElement('small')
    a.href = r.url
    a.textContent = r.title
    const pos = r.body.indexOf(words[0])
    detail.textContent =
      r.group + ' · ' + (pos > 46 ? '…' + r.text.slice(pos - 32, pos + 110) : r.text.slice(0, 140))
    a.append(detail)
    a.onpointermove = () => choose(i)
    a.onfocus = () => choose(i)
    a.onclick = () => {
      dialog.close()
      if (location.href === a.href) reveal()
    }
    hits.append(a)
  }
  hits.scrollTop = 0
  choose(0)
}
field.oninput = results
field.onkeydown = (e) => {
  if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
    e.preventDefault()
    choose(selected + (e.key === 'ArrowDown' ? 1 : -1), true)
  }
  if (e.key === 'Enter') hits.querySelector('.active')?.click()
}
$('#search').onclick = openSearch
if (/Mac|iPhone|iPad/.test(navigator.platform)) $('kbd').textContent = '⌘ K'
$('.entry button').onclick = () => dialog.close()
dialog.onclick = (e) => {
  if (e.target === dialog) dialog.close()
}
document.addEventListener('keydown', (e) => {
  if (((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'k') || (e.key === '/' && !dialog.open)) {
    e.preventDefault()
    openSearch()
  }
  if (e.key === 'Escape' && document.body.classList.contains('open')) {
    toggle(false)
    menu.focus()
  }
})
