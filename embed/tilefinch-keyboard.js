/* Tilefinch Community License 1.0 — see LICENSE, Part A.
   Optional single-line label editor for local panels. Never use for secrets. */
(() => {
    let editor = null, cancel = null;
    function open(page, initial, finish, limit = 32) {
        if (editor || !page || page.parentNode !== document.body ||
            typeof finish !== 'function' || typeof initial !== 'string' ||
            !Number.isInteger(limit) || limit < 1 || limit > 128 ||
            initial.length > 2 * limit || Array.from(initial).length > limit) return false;

        const draft = Array.from(initial);
        const previous = document.activeElement;
        const display = page.style.display;
        let shifted = false;
        const root = document.createElement('div');
        root.setAttribute('data-tf-group', '');
        root.setAttribute('role', 'dialog');
        root.setAttribute('aria-label', 'Edit label');
        root.style.cssText = 'position:fixed;left:0;top:0;width:100vw;height:100vh;' +
            'background:#10212b;color:#fff;font:20px sans-serif;z-index:1000';
        const output = document.createElement('div');
        output.style.cssText = 'position:absolute;top:4vh;left:3vw;width:94vw;overflow:hidden;white-space:nowrap';
        root.appendChild(output);
        function show() {
            const n = Math.max(8, Math.floor(innerWidth / 24) - 2);
            output.textContent = (draft.length > n ? '…' : '') + draft.slice(-n).join('') + '|';
        }
        function close(save) {
            if (editor !== root) return;
            editor = null;
            cancel = null;
            document.removeEventListener('keydown', escape);
            root.remove();
            page.style.display = display;
            if (previous && previous.focus) previous.focus();
            finish(save ? draft.join('') : null);
        }
        function escape(e) {
            if (e.key === 'Escape') { e.preventDefault(); close(false); }
        }
        function key(label, row, col, span, color, press) {
            const button = document.createElement('button');
            button.type = 'button';
            button.style.cssText = 'position:absolute;border:1px solid #597782;border-radius:6px;' +
                'text-align:center;font:18px sans-serif;color:white;background:' + color +
                ';top:' + (16 + 16.5 * row) + 'vh;height:15vh;left:' + (1.5 + 9.8 * col) +
                'vw;width:' + (9.8 * span - 1) + 'vw';
            button.textContent = label;
            button.onclick = () => { if (editor === root) press(); };
            root.appendChild(button);
            return button;
        }
        function insert(c) {
            if (draft.length < limit) { draft.push(c); show(); }
        }
        const keys = [], letters = '1234567890qwertyuiopasdfghjkl-zxcvbnm.,_';
        for (let i = 0; i < letters.length; ++i) {
            keys.push(key(letters[i], Math.floor(i/10), i%10, 1, '#21404e',
                () => insert(keys[i].textContent)));
        }
        key('Shift', 4, 0, 2, '#32576b', () => {
            shifted = !shifted;
            keys.forEach((button, i) => {
                button.textContent = shifted ? letters[i].toUpperCase() : letters[i];
            });
        });
        key('Space', 4, 2, 2, '#32576b', () => insert(' '));
        key('Erase', 4, 4, 2, '#32576b', () => { draft.pop(); show(); });
        key('Cancel', 4, 6, 2, '#704453', () => close(false));
        key('Done', 4, 8, 2, '#106855', () => close(true));
        show();
        document.body.appendChild(root);
        page.style.display = 'none';
        editor = root;
        cancel = () => close(false);
        document.addEventListener('keydown', escape);
        keys[0].focus();
        return true;
    }
    window.TilefinchKeyboard = Object.freeze({open, cancel() { if (cancel) cancel(); }});
})();
