const express = require('express');
const { createServer } = require('http');
const { WebSocketServer } = require('ws');
const os = require('os');

const app = express();
const server = createServer(app);
const wss = new WebSocketServer({ server });

const PORT = 3005;

// Redirect .local to IP address for stable WebSocket connections
app.use((req, res, next) => {
  if (req.hostname && req.hostname.endsWith('.local')) {
    const ips = getLocalIPs();
    if (ips.length > 0) {
      return res.redirect(`http://${ips[0]}:${PORT}${req.originalUrl}`);
    }
  }
  next();
});

// Serve static files from public directory
app.use(express.static('public'));

// Clean URLs (no .html needed)
app.get('/simulator', (req, res) => res.sendFile(__dirname + '/public/simulator.html'));
app.get('/driver', (req, res) => res.sendFile(__dirname + '/public/driver.html'));

// Single car state (one car per server/ESP32)
const car = {
  simulatorWs: null,
  throttleWs: null,
  steeringWs: null,
  throttleValue: 0,
  steeringValue: 0,
  throttleSwapsLeft: 3,
  steeringSwapsLeft: 3
};

// Get local IP addresses for display
function getLocalIPs() {
  const interfaces = os.networkInterfaces();
  const ips = [];
  for (const name of Object.keys(interfaces)) {
    for (const iface of interfaces[name]) {
      if (iface.family === 'IPv4' && !iface.internal) {
        ips.push(iface.address);
      }
    }
  }
  return ips;
}

// Send JSON message to a WebSocket
function send(ws, type, data = {}) {
  if (ws && ws.readyState === 1) { // OPEN
    ws.send(JSON.stringify({ type, ...data }));
    return true;
  }
  return false;
}

// Reboot endpoint - resets car state and kicks all players
app.get('/reboot', (req, res) => {
  // Close all player connections
  if (car.throttleWs) {
    car.throttleWs.close();
    car.throttleWs = null;
  }
  if (car.steeringWs) {
    car.steeringWs.close();
    car.steeringWs = null;
  }
  // Reset values
  car.throttleValue = 0;
  car.steeringValue = 0;
  car.throttleSwapsLeft = 3;
  car.steeringSwapsLeft = 3;
  // Broadcast updated status to any remaining clients (lobby, simulator)
  broadcastStatus();
  // Redirect back to lobby
  res.redirect('/');
});

// Broadcast player status to ALL connected clients
function broadcastStatus() {
  const status = {
    throttleConnected: !!car.throttleWs,
    steeringConnected: !!car.steeringWs
  };

  // Send to all connected clients (lobby, simulator, and players)
  wss.clients.forEach((client) => {
    if (client.readyState === 1) { // OPEN
      const msg = { type: 'player-status', ...status };

      // Add otherConnected for players (used by swap button)
      if (client.role === 'throttle') {
        msg.otherConnected = !!car.steeringWs;
      } else if (client.role === 'steering') {
        msg.otherConnected = !!car.throttleWs;
      }

      client.send(JSON.stringify(msg));
    }
  });
}

// Heartbeat to detect dead connections
const HEARTBEAT_INTERVAL = 10000; // 10 seconds
const HEARTBEAT_TIMEOUT = 5000;   // 5 seconds to respond

setInterval(() => {
  wss.clients.forEach((ws) => {
    if (ws.isAlive === false) {
      // Connection is dead, terminate it
      console.log('Terminating dead connection');
      return ws.terminate();
    }
    ws.isAlive = false;
    ws.ping();
  });
}, HEARTBEAT_INTERVAL);

// WebSocket connection handling
wss.on('connection', (ws) => {
  console.log('Client connected');
  ws.role = null;
  ws.isAlive = true;

  ws.on('pong', () => {
    ws.isAlive = true;
  });

  // Send current status to new client immediately
  send(ws, 'player-status', {
    throttleConnected: !!car.throttleWs,
    steeringConnected: !!car.steeringWs
  });

  ws.on('message', (data) => {
    let msg;
    try {
      msg = JSON.parse(data);
    } catch (e) {
      return;
    }

    switch (msg.type) {
      case 'register-simulator': {
        car.simulatorWs = ws;
        ws.role = 'simulator';
        const localIPs = getLocalIPs();
        send(ws, 'simulator-ready', {
          ips: localIPs,
          port: PORT
        });
        console.log('Simulator registered');
        break;
      }

      case 'join': {
        const { role } = msg;

        // Check if role is already taken
        if (role === 'throttle' && car.throttleWs) {
          send(ws, 'join-error', { message: 'Throttle role is already taken!' });
          return;
        }
        if (role === 'steering' && car.steeringWs) {
          send(ws, 'join-error', { message: 'Steering role is already taken!' });
          return;
        }

        // Assign the role
        if (role === 'throttle') {
          car.throttleWs = ws;
          ws.role = 'throttle';
          send(ws, 'join-success', {
            role,
            swapsLeft: car.throttleSwapsLeft,
            otherConnected: !!car.steeringWs
          });
        } else if (role === 'steering') {
          car.steeringWs = ws;
          ws.role = 'steering';
          send(ws, 'join-success', {
            role,
            swapsLeft: car.steeringSwapsLeft,
            otherConnected: !!car.throttleWs
          });
        }

        broadcastStatus();
        console.log(`Player joined as ${role}`);
        break;
      }

      case 'swap-request': {
        // Verify both players are connected AND their sockets are open
        if (!car.throttleWs || !car.steeringWs ||
            car.throttleWs.readyState !== 1 || car.steeringWs.readyState !== 1) {
          send(ws, 'swap-error', { message: 'Both players must be connected to swap!' });
          return;
        }

        // Detect if swap is initiated from dashboard (non-player)
        const requesterRole = ws.role;
        const isDashboardSwap = !requesterRole || (requesterRole !== 'throttle' && requesterRole !== 'steering');

        // For dashboard swaps, use throttle's swap count
        const effectiveRole = isDashboardSwap ? 'throttle' : requesterRole;
        const swapsLeft = effectiveRole === 'throttle' ? car.throttleSwapsLeft : car.steeringSwapsLeft;

        if (swapsLeft <= 0) {
          send(ws, 'swap-error', { message: 'No swaps remaining!' });
          return;
        }

        // Decrement appropriate swap count
        if (effectiveRole === 'throttle') {
          car.throttleSwapsLeft--;
        } else {
          car.steeringSwapsLeft--;
        }

        // Swap the WebSocket references
        const tempWs = car.throttleWs;
        car.throttleWs = car.steeringWs;
        car.steeringWs = tempWs;

        // Swap the swap counts too
        const tempSwaps = car.throttleSwapsLeft;
        car.throttleSwapsLeft = car.steeringSwapsLeft;
        car.steeringSwapsLeft = tempSwaps;

        // Update roles on both sockets
        car.throttleWs.role = 'throttle';
        car.steeringWs.role = 'steering';

        // Reset input values on swap
        car.throttleValue = 0;
        car.steeringValue = 0;

        // Notify both players of the swap
        send(car.throttleWs, 'swap-complete', {
          newRole: 'throttle',
          swapsLeft: car.throttleSwapsLeft,
          otherConnected: true
        });
        send(car.steeringWs, 'swap-complete', {
          newRole: 'steering',
          swapsLeft: car.steeringSwapsLeft,
          otherConnected: true
        });

        // Update simulator with zeroed inputs
        send(car.simulatorWs, 'car-input', {
          throttle: 0,
          steering: 0
        });

        // Notify dashboard if it initiated the swap
        if (isDashboardSwap) {
          send(ws, 'swap-complete', { swapsLeft: car.throttleSwapsLeft });
        }

        // Broadcast updated status to all clients
        broadcastStatus();

        console.log(`Players swapped roles`);
        break;
      }

      case 'throttle-input': {
        if (ws.role !== 'throttle') return;
        car.throttleValue = msg.value; // -1 to 1

        send(car.simulatorWs, 'car-input', {
          throttle: car.throttleValue,
          steering: car.steeringValue
        });
        break;
      }

      case 'steering-input': {
        if (ws.role !== 'steering') return;
        car.steeringValue = msg.value; // -1 to 1

        send(car.simulatorWs, 'car-input', {
          throttle: car.throttleValue,
          steering: car.steeringValue
        });
        break;
      }
    }
  });

  ws.on('close', () => {
    console.log('Client disconnected');

    if (ws.role === 'simulator') {
      car.simulatorWs = null;
      // Notify all players
      send(car.throttleWs, 'car-disconnected');
      send(car.steeringWs, 'car-disconnected');
    } else if (ws.role === 'throttle') {
      car.throttleWs = null;
      car.throttleValue = 0;
      car.throttleSwapsLeft = 3; // Reset swaps for next player
      send(car.simulatorWs, 'car-input', {
        throttle: 0,
        steering: car.steeringValue
      });
      broadcastStatus();
      console.log('Throttle player left');
    } else if (ws.role === 'steering') {
      car.steeringWs = null;
      car.steeringValue = 0;
      car.steeringSwapsLeft = 3; // Reset swaps for next player
      send(car.simulatorWs, 'car-input', {
        throttle: car.throttleValue,
        steering: 0
      });
      broadcastStatus();
      console.log('Steering player left');
    }
  });
});

// Start server
server.listen(PORT, '0.0.0.0', () => {
  console.log(`\n🏎️  Racecar Server Running!\n`);
  console.log(`Local:    http://localhost:${PORT}`);

  const ips = getLocalIPs();
  if (ips.length > 0) {
    console.log(`Network:  http://${ips[0]}:${PORT}`);
    console.log(`\nPlayers on your WiFi can connect using the network address above.`);
  }

  console.log(`\nOpen /simulator to view the car.`);
  console.log(`Players visit the root URL and pick Throttle or Steering!\n`);
});
