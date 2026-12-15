import {build} from 'esbuild';
import {compile} from 'svelte/compiler';
import {readFileSync} from 'node:fs';

for (const name of ['vanilla','react','preact','vue','svelte']) {
    await build({
        entryPoints: [name + '.js'], outfile: 'out/' + name + '.js',
        bundle: true, minify: true, target: 'es2020', format: 'iife',
        define: {'process.env.NODE_ENV':'"production"', __VUE_OPTIONS_API__:'false',
                 __VUE_PROD_DEVTOOLS__:'false', __VUE_PROD_HYDRATION_MISMATCH_DETAILS__:'false'},
        plugins: [{name:'panel', setup(b) {
            b.onLoad({filter:/\.svelte$/}, ({path}) => ({
                contents:compile(readFileSync(path,'utf8'), {filename:path, generate:'client'}).js.code
            }));
        }}]
    });
}
