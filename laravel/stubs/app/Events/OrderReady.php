<?php

namespace App\Events;

use Illuminate\Broadcasting\InteractsWithSockets;
use Illuminate\Broadcasting\PrivateChannel;
use Illuminate\Contracts\Broadcasting\ShouldBroadcastNow;

final class OrderReady implements ShouldBroadcastNow
{
    use InteractsWithSockets;

    public function __construct(private int $userId, public int $order) {}

    public function broadcastOn(): array
    {
        return [new PrivateChannel('orders.'.$this->userId)];
    }

    public function broadcastAs(): string
    {
        return 'OrderReady';
    }
}
