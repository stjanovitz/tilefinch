<script>
    import {onMount} from 'svelte';
    import {connect, change} from './panel';
    let data = $state({detail:false,n:0});
    onMount(() => connect(v => {data=v;}));
</script>
<main><h1>{data.detail ? 'Circuit A' : 'Overview'}</h1><output>Power: {data.n} W</output><section data-on={String((data.n & 1) ^ Number(data.detail))}></section><button onclick={() => change(data.detail)}>{data.detail ? 'Back' : 'Details'}</button></main>
