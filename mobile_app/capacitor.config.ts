import type { CapacitorConfig } from '@capacitor/cli';

const config: CapacitorConfig = {
  appId: 'com.todohelper.mobile',
  appName: 'ToDoHelper',
  webDir: 'dist',
  backgroundColor: '#070709',
  server: {
    // Allow direct LAN HTTP requests to the ESP32-S31 device (e.g. http://192.168.x.x)
    androidScheme: 'http',
    cleartext: true,
  },
  android: {
    allowMixedContent: true,
    backgroundColor: '#070709',
  },
  ios: {
    backgroundColor: '#070709',
    contentInset: 'always',
  },
};

export default config;
