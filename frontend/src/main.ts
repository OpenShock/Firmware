// First: the modules below use what this fills in while they load
import './lib/browserFallbacks';

import { mount } from 'svelte';
import './app.css';
import App from './App.svelte';

const app = mount(App, { target: document.getElementById('app')! });

export default app;
