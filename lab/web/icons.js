const paths = {
    folder: 'M3 6q0-2 2-2h5l3 3h6q2 0 2 2v9q0 2-2 2H5q-2 0-2-2z',
    down: 'm6 9 6 6 6-6',
    layers: 'm2 7 10-5 10 5-10 5zM2 12l10 5 10-5M2 17l10 5 10-5',
    download: 'M12 3v12m-5-5 5 5 5-5M3 15v5h18v-5',
    sliders: 'M3 6h5m4 0h9M3 12h11m4 0h3M3 18h4m4 0h10M8 4h4v4H8zM14 10h4v4h-4zM7 16h4v4H7z',
    code: 'm7 6-6 6 6 6m10-12 6 6-6 6M14 3l-4 18',
    sun: 'M17 12a5 5 0 1 0-10 0 5 5 0 1 0 10 0M12 2v2m0 16v2M2 12h2m16 0h2M5 5l1.5 1.5m11 11L19 19M5 19l1.5-1.5m11-11L19 5',
    moon: 'M21 14A9 9 0 0 1 10 3a9 9 0 1 0 11 11Z',
    fan: 'M12 10C7 7 9 2 13 2s6 4 1 9c6-3 10 2 7 6s-7 2-8-3c2 7-5 10-8 5s1-7 5-6C3 15 0 8 5 6q3-1 6 4M14 12a2 2 0 1 1-4 0 2 2 0 1 1 4 0',
    alert: 'm12 3 10 17H2zM12 9v4m0 3v.3',
    clock: 'M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0M12 6v6l4 2',
    undo: 'M8 5 3 10l5 5M4 10h11q6 0 6 6v2',
    redo: 'm16 5 5 5-5 5m4-5H9q-6 0-6 6v2',
    reset: 'M3 4v6h6M4 9a8.5 8.5 0 1 1 0 7',
    play: 'M6 4v16l14-8z',
    pause: 'M8 5v14m8-14v14',
    cube: 'm12 2 9 5v10l-9 5-9-5V7zm0 20V12L3 7m9 5 9-5M7 5l9 5',
    temp: 'M9 14V5a3 3 0 0 1 6 0v9a5 5 0 1 1-6 0M12 17V9m6-3h2m-2 4h2',
    drop: 'M12 2C9 7 5 10 5 14a7 7 0 0 0 14 0c0-4-4-7-7-12zM9 14q0 3 3 3',
    minus: 'M5 12h14',
    plus: 'M5 12h14M12 5v14',
    expand: 'M3 9V3h6m6 0h6v6m0 6v6h-6m-6 0H3v-6',
    pulse: 'M2 12h5l3-9 4 18 3-9h5',
    first: 'M5 5v14m14 0L9 12l10-7z',
    prev: 'M6 5v14m12-1-8-6 8-6z',
    next: 'M18 5v14M6 6l8 6-8 6z',
    chart: 'M2 18l6-9 5 6 8-11',
    list: 'M8 6h13M8 12h13M8 18h13M3 6h1m-1 6h1m-1 6h1',
    table: 'M3 4h18v16H3zM3 9h18M3 14h18M10 9v11',
    chip: 'M5 5h14v14H5zM9 2v3m6-3v3M9 19v3m6-3v3M2 9h3m-3 6h3m14-6h3m-3 6h3M9 9h6v6H9z',
    x: 'm5 5 14 14M19 5 5 19',
    bolt: 'M14 2 4 14h7l-1 8 10-12h-7z',
}
export function icon(name) {
    return `<svg class="icon" viewBox="0 0 24 24" aria-hidden="true" stroke-linejoin="round" stroke-linecap="round" stroke="currentColor" stroke-width="${name === 'pause' ? 4 : 1.75}" fill="${name === 'play' ? 'currentColor' : 'none'}"><path d="${paths[name]}"/></svg>`
}
document.querySelectorAll('[data-icon]').forEach((el) => {
    if (!el.textContent && el.title) el.setAttribute('aria-label', el.title)
    el.insertAdjacentHTML('afterbegin', icon(el.dataset.icon))
})
