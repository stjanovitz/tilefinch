export const root = document.getElementById('root');
export function connect(update) {
    let detail = false, n = 0;
    addEventListener('popstate', () => {
        detail = location.hash === '#detail';
        update({detail,n});
    });
    tilefinch.on('sample', value => { n=value; update({detail,n}); });
    update({detail,n});
    // Signal readiness after the first real component commit.
    function ready() {
        if (root.querySelector('button')) tilefinch.ready();
        else requestAnimationFrame(ready);
    }
    ready();
}
export function change(detail) {
    if (detail) history.back();
    else {
        history.pushState({}, '', '#detail');
        dispatchEvent(new Event('popstate'));
    }
}
export function panel(h, {detail,n}) {
    return h('main', {}, [
        h('h1', {}, detail ? 'Circuit A' : 'Overview'),
        h('output', {}, 'Power: ' + n + ' W'),
        h('section', {'data-on':String((n & 1) ^ Number(detail))}, ''),
        h('button', {onClick:() => change(detail)}, detail ? 'Back' : 'Details')
    ]);
}
