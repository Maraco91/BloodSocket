<?php
// Copied over config/reverb.php of the test app: Reverb's own settings, with TLS and
// several processes on one port.
$settings = require __DIR__.'/../vendor/laravel/reverb/config/reverb.php';
$settings['servers']['reverb']['options'] = [
    'tcp' => ['so_reuseport' => true],
    'tls' => ['local_cert' => getenv('BENCH_CERT'), 'local_pk' => getenv('BENCH_KEY'), 'verify_peer' => false],
];

return $settings;
