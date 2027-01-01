<?php
// Add this array to connections.bloodsocket in config/broadcasting.php.
return [
    'driver' => 'pusher',
    'key' => env('BLOOD_APP_KEY'),
    'secret' => env('BLOOD_APP_SECRET'),
    'app_id' => env('BLOOD_APP_ID'),
    'options' => [
        'host' => env('BLOOD_HOST'),
        'port' => (int) env('BLOOD_PORT', 8443),
        'scheme' => 'https',
        'useTLS' => true,
        'cluster' => 'mt1',
        // Only for encrypted channels: see laravel/README.md.
        'encryption_master_key_base64' => env('BLOOD_ENCRYPTION_KEY', ''),
    ],
    // Certificate file to trust, for one that PHP does not know, such as the test certificate.
    'client_options' => array_filter(['verify' => env('BLOOD_CA')]),
];
