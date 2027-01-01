<?php
// Test-only Laravel application. Never install this file as a public route.
use App\Models\User;
use App\Events\OrderReady;
use Illuminate\Contracts\Http\Kernel;
use Illuminate\Http\Request;
use Illuminate\Support\Facades\Auth;
use Illuminate\Support\Facades\Broadcast;
use Illuminate\Support\Facades\Gate;
use Illuminate\Support\Facades\Route;

if (PHP_SAPI !== 'cli-server' || getenv('APP_ENV') !== 'testing' ||
    $_SERVER['REMOTE_ADDR'] !== '127.0.0.1' || !getenv('LAB_TOKEN')) {
    http_response_code(403);
    exit;
}
if ($_SERVER['REQUEST_URI'] === '/ready') {
    echo 'ok';
    exit;
}

$base = getenv('LARAVEL_APP') ?: '/app';
require $base.'/vendor/autoload.php';
$app = require $base.'/bootstrap/app.php';
$kernel = $app->make(Kernel::class);
$request = Request::capture();
$app->instance('request', $request);
$kernel->bootstrap();
$installed = getenv('LAB_INSTALLED') === '1';
if (!$installed) {
    require __DIR__.'/../laravel/stubs/app/Events/OrderReady.php';
}
$cfg = $installed ? config('broadcasting.connections.bloodsocket') : require __DIR__.'/../laravel/stubs/config/bloodsocket.php';
if (($cfg['driver'] ?? '') !== 'pusher') {
    throw new RuntimeException('Missing BloodSocket connection');
}
$cfg['client_options'] = ['verify' => getenv('BS_TLS_CERT')];
config(['broadcasting.default' => 'bloodsocket', 'broadcasting.connections.bloodsocket' => $cfg]);

$id = (int) $request->header('X-Test-User');
if (!hash_equals(getenv('LAB_TOKEN'), (string) $request->bearerToken()) || !in_array($id, [7, 8], true)) {
    http_response_code(403);
    exit;
}
$user = new User(['name' => $id === 7 ? 'Alice' : 'Bruno']);
$user->id = $id;
Auth::setUser($user);
Gate::define('join-room', static fn ($user, $room) => $room === '7');
Broadcast::routes(['middleware' => []]);
require ($installed ? $base.'/routes/channels.php' : __DIR__.'/../laravel/stubs/routes/channels.php');

Route::post('/emit', static function () {
    broadcast(new OrderReady(7, 271))->toOthers();
    Broadcast::connection()->broadcast(['news', 'presence-room.7'], 'Alert', ['seq' => 1]);
    Broadcast::connection()->getPusher()->triggerBatch([
        ['channel' => 'news', 'name' => 'Alert', 'data' => ['seq' => 2]],
        ['channel' => 'private-orders.7', 'name' => 'Alert', 'data' => ['seq' => 3]],
    ]);
    Broadcast::connection()->broadcast(['private-encrypted-orders.7'], 'Secret', ['pin' => 'swordfish']);
    return ['laravel' => app()->version(), 'pusher' => \Composer\InstalledVersions::getPrettyVersion('pusher/pusher-php-server')];
});
$response = $kernel->handle($request);
$response->send();
$kernel->terminate($request, $response);
