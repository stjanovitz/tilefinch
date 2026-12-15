import {render,h} from 'preact';
import {panel,connect,root} from './panel';
connect(data => render(panel(h,data),root));
