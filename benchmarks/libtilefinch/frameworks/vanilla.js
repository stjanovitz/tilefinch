import {connect,root,change} from './panel';
root.innerHTML = '<main><h1></h1><output></output><section></section><button></button></main>';
const [heading,value,light,button] = root.firstElementChild.children;
let current = false;
button.onclick = () => change(current);
connect(({detail,n}) => {
    current = detail;
    heading.textContent = detail ? 'Circuit A' : 'Overview';
    value.textContent = 'Power: ' + n + ' W';
    light.setAttribute('data-on',String((n&1)^Number(detail)));
    button.textContent = detail ? 'Back' : 'Details';
});
