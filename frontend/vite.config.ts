import { paraglideVitePlugin } from '@inlang/paraglide-js';
import { svelte, vitePreprocess } from '@sveltejs/vite-plugin-svelte';
import tailwindcss from '@tailwindcss/vite';
import license from 'rollup-plugin-license';
import { visualizer } from 'rollup-plugin-visualizer';
import type { Plugin } from 'vite';
import devtoolsJson from 'vite-plugin-devtools-json';
import { viteSingleFile } from 'vite-plugin-singlefile';
import { defineConfig } from 'vitest/config';

function jsBannerPlugin(banner: string): Plugin {
  return {
    name: 'js-banner',
    enforce: 'post',
    generateBundle(_, bundle) {
      for (const chunk of Object.values(bundle)) {
        if (chunk.type === 'chunk') {
          chunk.code = banner + '\n' + chunk.code;
        }
      }
    },
  };
}

export default defineConfig(({ mode }) => {
  const analyze = process.env.ANALYZE === 'true';
  const isProduction = mode === 'production';

  return {
    resolve: {
      // svelte-core is a workspace package with its own node_modules, so without this its
      // components bundle whatever versions its devDependencies resolve to. Resolve its
      // runtime peers from this app so the versions pinned in package.json are what ships
      // (e.g. tailwind-variants >=3.3 vendors tailwind-merge and adds ~80 kB).
      dedupe: [
        'bits-ui',
        'svelte-sonner',
        '@lucide/svelte',
        '@internationalized/date',
        'tailwind-merge',
        'tailwind-variants',
        'clsx',
      ],
    },

    define: {
      // English is the only locale this UI ships, see the svelte-core paraglide plugin below.
      'globalThis.__PARAGLIDE_STATIC_LOCALE__': JSON.stringify('en'),
    },

    publicDir: 'static',

    build: {
      target: 'es2024',
      outDir: 'build',
      rolldownOptions: {
        output: {
          // The banner below points at LICENSES.txt, which carries every third-party notice.
          comments: { legal: false },
        },
        optimization: {
          inlineConst: { pass: 2 },
        },
        treeshake: isProduction
          ? { manualPureFunctions: ['console.log', 'console.debug', 'console.trace'] }
          : undefined,
      },
    },

    server: {
      // Pipe browser console errors and warnings into the dev terminal.
      forwardConsole: true,
    },

    plugins: [
      svelte({
        // Inline instead of svelte.config.js, matching the cloud frontend's SvelteKit 3 setup.
        preprocess: vitePreprocess(),
        compilerOptions: {
          runes: true,
          modernAst: true,
          // Await expressions in components (script top level, $derived, markup).
          // The flag disappears in Svelte 6, where this becomes the default.
          experimental: {
            async: true,
          },
        },
      }),
      tailwindcss(),
      // svelte-core's own catalog, so its messages compile in dev and build instead of relying
      // on the package's `prepare` script. This UI is English only: the static locale lets the
      // bundler drop every other locale's strings. `outdir` is explicit because the plugin
      // resolves the config file's relative outdir against this root.
      paraglideVitePlugin({
        project: './packages/svelte-core/project.inlang',
        outdir: './packages/svelte-core/src/lib/paraglide',
        outputStructure: 'message-modules',
        strategy: ['baseLocale'],
        emitGitIgnore: false,
        emitPrettierIgnore: false,
        // Paraglide's locale-specialized build contract; `define` above pins it to English.
        experimentalStaticLocale: '/** @type {any} */ (globalThis).__PARAGLIDE_STATIC_LOCALE__',
      }),
      devtoolsJson(),
      jsBannerPlugin('/*! For license information, see LICENSES.txt */'),
      viteSingleFile(),
      license({
        thirdParty: {
          includePrivate: true,
          includeSelf: true,
          multipleVersions: true,
          output: {
            file: './build/LICENSES.txt',
          },
        },
      }),

      ...(analyze
        ? [
            visualizer({
              filename: 'build/stats.html',
              template: 'treemap',
              gzipSize: true,
              brotliSize: true,
              open: true,
            }),
            visualizer({
              filename: 'build/stats.json',
              template: 'raw-data',
            }),
          ]
        : []),
    ],

    test: {
      // A test that runs no assertions fails instead of silently passing.
      expect: { requireAssertions: true },
      projects: [
        {
          extends: true,
          test: {
            name: 'unit',
            environment: 'node',
            include: ['src/**/*.{test,spec}.{js,ts}'],
            exclude: ['src/**/*.{test,spec}.{component,svelte}.{js,ts}'],
          },
        },
        {
          extends: true,
          // Resolve Svelte to its browser (client) build so that `mount` and
          // other client-only APIs are available in the jsdom test environment.
          resolve: { conditions: ['browser', 'module', 'svelte', 'development', 'production'] },
          test: {
            name: 'components',
            environment: 'jsdom',
            include: ['src/**/*.{test,spec}.{component,svelte}.{js,ts}'],
            setupFiles: ['./vitest.setup.ts'],
          },
        },
      ],
    },
  };
});
