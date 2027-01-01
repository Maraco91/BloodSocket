<?php
// CLI installer for the application source. Never overwrite an existing file.
if (PHP_SAPI !== 'cli' || !isset($argv[1])) {
    exit(2);
}
$root = realpath($argv[1]);
if (!$root || !is_file($root.'/artisan') || !is_file($root.'/bootstrap/app.php')) {
    fwrite(STDERR, "Pass the root folder of the Laravel project.\n");
    exit(1);
}
$apply = ($argv[2] ?? '') === '--apply';
// Every file sits under stubs/ at the path it takes in the application.
$files = [
    'config/bloodsocket.php',
    'config/broadcasting.php',
    'routes/channels.php',
    'app/Events/OrderReady.php',
    'resources/js/bloodsocket/client.mjs',
    'resources/js/bloodsocket/echo.mjs',
];
foreach ($files as $to) {
    $source = __DIR__.'/stubs/'.$to;
    $out = $root.'/'.$to;
    if (file_exists($out) || is_link($out)) {
        $same = is_file($out) && hash_file('sha256', $out) === hash_file('sha256', $source);
        echo ($same ? 'Already there: ' : 'Exists, merge by hand: ').$to.PHP_EOL;
        continue;
    }
    if (!$apply) {
        echo 'Would create: '.$to.PHP_EOL;
        continue;
    }
    $dir = dirname($out);
    if (!is_dir($dir) && !mkdir($dir, 0755, true)) {
        exit(1);
    }
    $f = fopen($out, 'xb');
    if (!$f || fwrite($f, file_get_contents($source)) !== filesize($source)) {
        exit(1);
    }
    fclose($f);
    echo 'Created: '.$to.PHP_EOL;
}
echo "See laravel/README.md for dependencies, .env settings, authorization, route registration and the JS import.\n";
