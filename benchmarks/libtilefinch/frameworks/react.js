import {createElement, useState, useEffect} from 'react';
import {createRoot} from 'react-dom/client';
import {panel,connect,root} from './panel';
function Dashboard() {
    const [data,set] = useState({detail:false,n:0});
    useEffect(() => { connect(set); }, []);
    return panel(createElement,data);
}
createRoot(root).render(createElement(Dashboard));
