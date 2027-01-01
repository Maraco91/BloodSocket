<?php
// Only for an app without an existing config/broadcasting.php.
return [
    'default' => env('BROADCAST_CONNECTION', 'null'),
    'connections' => [
        'bloodsocket' => require __DIR__.'/bloodsocket.php',
        'null' => ['driver' => 'null'],
    ],
];
