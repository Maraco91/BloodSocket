import { createEcho } from './client.mjs'

export default createEcho({
  key: import.meta.env.VITE_BLOOD_APP_KEY,
  host: import.meta.env.VITE_BLOOD_HOST,
  port: import.meta.env.VITE_BLOOD_PORT || 8443,
})
