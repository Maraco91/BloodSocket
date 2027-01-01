import Echo from 'laravel-echo'
import Pusher from 'pusher-js'

// By default Laravel decides who may join a channel, through the session of the page.
const laravelAuthorization = {
  endpoint: '/broadcasting/auth',
  transport: 'ajax',
  headersProvider: () => ({
    'X-CSRF-TOKEN': document.querySelector('meta[name="csrf-token"]').content,
  }),
}

export function createEcho({
  key,
  host,
  port = 8443,
  authorization = laravelAuthorization,
  withoutInterceptors = false,
}) {
  if (!key || !host || !Number.isInteger(+port) || port < 1 || port > 65535) {
    throw Error('Missing BloodSocket endpoint')
  }
  const client = new Pusher(key, {
    cluster: 'mt1',
    forceTLS: true,
    enabledTransports: ['ws', 'wss'],
    disableStats: true,
    wsHost: host,
    wssPort: +port,
    channelAuthorization: authorization,
  })
  return new Echo({ broadcaster: 'pusher', key, client, withoutInterceptors })
}
