import React from 'react';
import ReactDOM from 'react-dom/client';
import App from './App';
import { initTheme } from './lib/theme';
import './styles/theme.css';
import './styles/remote.css';
import './styles/todos.css';
import './styles/words.css';
import './styles/ai.css';
import './styles/device.css';
import './styles/liquid-glass.css';

initTheme();

ReactDOM.createRoot(document.getElementById('root')!).render(
  <React.StrictMode>
    <App />
  </React.StrictMode>,
);
