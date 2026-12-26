// Has to run before anything else is loaded
import './lib/browserCompat';

import { mount } from 'svelte';
import './app.css';
import App from './App.svelte';

const app = mount(App, { target: document.getElementById('app')! });

export default app;
