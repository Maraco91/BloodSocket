<?php
use Illuminate\Support\Facades\Broadcast;
use Illuminate\Support\Facades\Gate;

Broadcast::channel('orders.{userId}', static fn ($user, $userId) =>
    (string) $user->getAuthIdentifier() === (string) $userId
);

// Define join-room in your app using the real room membership policy.
Broadcast::channel('room.{roomId}', static function ($user, $roomId) {
    if (! Gate::forUser($user)->allows('join-room', $roomId)) {
        return false;
    }

    return ['id' => (string) $user->getAuthIdentifier(), 'name' => $user->name];
});
