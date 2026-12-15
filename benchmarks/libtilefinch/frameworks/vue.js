import {createApp,h,ref,onMounted} from 'vue';
import {panel,connect,root} from './panel';
createApp({setup(){
    const data = ref({detail:false,n:0});
    onMounted(() => connect(v => {data.value=v;}));
    return () => panel(h,data.value);
}}).mount(root);
