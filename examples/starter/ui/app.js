/// <reference path="../types/desktop.d.ts" />
const output = document.querySelector('output');
document.querySelector('form').onsubmit = async event => {
    event.preventDefault();
    const name = document.querySelector('input').value;
    try {
        const result = await window.typephp.invoke('greet', {name});
        output.textContent = result.message + ' · 第 ' + result.count + ' 次问候';
    } catch (error) {
        output.textContent = error.message;
    }
};
document.querySelector('#quit').onclick = () => window.typephp.invoke('quit');
