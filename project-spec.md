# Split-Control RC Car Project Summary

## The Concept

A cooperative racing game where **two players control one car together**:

- **Player 1**: Controls forward/backward (throttle)
- **Player 2**: Controls left/right (steering)

Each player uses a **web app on their phone** that connects to the car over WiFi. No internet required - everything runs locally.

---

## How It Works

```
[Home WiFi Router]
       │
       ├── Car (ESP32) ──► Connects to WiFi, available at "racecar.local"
       │
       ├── Phone 1 ──► Opens racecar.local, enters car code, picks THROTTLE
       │
       └── Phone 2 ──► Opens racecar.local, enters car code, picks STEERING
```

### Jackbox-Style Join Flow

1. Car connects to your home WiFi on startup
2. Players stay on the same WiFi (keeps their internet!)
3. Players open `http://racecar.local` in their browser
4. Enter the car code, pick their role (Throttle or Steering)
5. Play!

### Easy Connection with mDNS

The ESP32 supports mDNS out of the box, making `racecar.local` work automatically:

```cpp
#include <ESPmDNS.h>
MDNS.begin("racecar");  // That's all it takes!
```

| Device        | .local Support                  |
| ------------- | ------------------------------- |
| iPhone/iPad   | ✅ Works automatically          |
| Android 12+   | ✅ Works automatically          |
| Older Android | ⚠️ May need IP address fallback |
| Mac           | ✅ Works automatically          |
| Windows 10+   | ✅ Works automatically          |

**Fallback**: For older Android devices, use the IP address directly (e.g., `http://192.168.1.47`). The car will display both options.

---

## Your Existing Car

You have a toy-grade RC car with:

- **Rear DC motor** (yellow & green wires) → Drives the back wheels
- **Front DC motor** (blue & white wires) → Steers the front wheels
- **Existing battery box** → Will power the new system

This is ideal for conversion - no servo needed, just two simple DC motors.

---

## Hardware Shopping List

### What You Need to Buy

| Part                  | Price (AliExpress) | Price (Amazon) | Notes                               |
| --------------------- | ------------------ | -------------- | ----------------------------------- |
| ESP32 Dev Board       | $3-5               | $8-10          | The brain - hosts WiFi and web apps |
| L9110S Motor Driver   | $1-2               | $5-6           | Controls both motors                |
| Jumper Wires (1 pack) | $2                 | $5             | For connections                     |

**Estimated Total: $6-15**

### Optional But Helpful

| Part               | Price  | Purpose                                                |
| ------------------ | ------ | ------------------------------------------------------ |
| Breadboard         | $2-3   | For testing on your desk before installing             |
| Soldering iron kit | $10-15 | For permanent connections (can also use tape/zip ties) |

### What You Already Have

- ✅ RC car chassis
- ✅ Drive motor
- ✅ Steering motor
- ✅ Battery box
- ✅ Wheels and mechanical parts

---

## Conversion Steps

### Step 1: Prepare the Car

1. Open the car (remove screws from bottom)
2. Identify the wires:
   - Yellow & Green → Rear drive motor
   - Blue & White → Front steering motor
   - Red & Black → Battery power
3. Desolder or cut the motor wires from the old green receiver board
4. Remove the old board entirely

### Step 2: Wire the New Electronics

```
Battery Box ──► ESP32 (power via VIN pin)
           ──► L9110S Motor Driver (power via VCC)

ESP32 GPIO pins ──► L9110S control inputs (4 wires)

L9110S Output A ──► Rear motor (yellow/green wires)
L9110S Output B ──► Front motor (blue/white wires)
```

_Detailed wiring diagram to be provided when you have the parts_

### Step 3: Mount Everything

- Use zip ties, double-sided tape, or hot glue
- Secure ESP32 and motor driver to the car chassis
- Make sure nothing interferes with moving parts

### Step 4: Flash the Code

- Connect ESP32 to computer via USB
- Upload the server code (to be provided)
- Configure your home WiFi credentials in the code

### Step 5: Play!

- Power on the car
- Connect phones to your home WiFi
- Open `http://racecar.local` in browser
- Enter car code, pick role (Throttle or Steering)
- Race!

---

## Technical Details

### Why Latency Won't Be a Problem

| Step                 | Time         |
| -------------------- | ------------ |
| Phone → WiFi → ESP32 | 5-20ms       |
| ESP32 processing     | <1ms         |
| **Total round trip** | **~10-50ms** |

Human reaction time is 200-300ms, so 20-50ms feels instant.

### Why It's Fast

- **All local** - No internet servers, just local WiFi
- **WebSockets** - Constant open connection, no reconnection delays
- **ESP32 speed** - 240MHz processor dedicated to this task

---

## Game Features

Keeping it simple for now:

- ✅ Forward / Backward (throttle control)
- ✅ Left / Right (steering control)

Future possibilities (not in scope currently):

- Speed boost
- Honk/sound
- LED lights
- Lap timer

---

## Software Components

### 1. Simulator (For Testing Now)

A web app with a virtual car to test the split-control concept before hardware arrives:

- Jackbox-style join flow
- Two phones connect and control a virtual car on screen
- Tests the full experience without hardware

### 2. Lobby/Join Page

- Enter car code
- Select role: THROTTLE or STEERING
- Shows connection status

### 3. Throttle Controller App

Touch-friendly interface for Player 1:

- Forward button/zone
- Backward button/zone
- Visual feedback showing current input

### 4. Steering Controller App

Touch-friendly interface for Player 2:

- Left / Right controls
- Visual feedback showing current direction

### 5. ESP32 Server Code

Runs on the car:

- Connects to home WiFi
- Registers `racecar.local` via mDNS
- Hosts the web apps
- Handles WebSocket connections from both players
- Combines throttle + steering inputs
- Sends PWM signals to motor driver

---

## Project Decisions

| Decision         | Choice               | Reason                                    |
| ---------------- | -------------------- | ----------------------------------------- |
| Number of cars   | 1 for now            | Get it working first, expand later        |
| WiFi setup       | Join home network    | Players keep internet, Jackbox-style flow |
| Easy joining     | mDNS (racecar.local) | No need to find IP addresses              |
| Android fallback | Show IP address too  | Older Android doesn't support .local      |
| Game features    | Basic only           | Forward/back + left/right, nothing fancy  |

---

## Next Steps

### Immediate (Now)

- [x] Review project summary
- [x] Decide on WiFi approach (Jackbox-style)
- [x] Decide on features (basic controls only)
- [ ] Order parts (ESP32, L9110S, jumper wires)
- [ ] Test simulator with a friend

### While Waiting for Parts

- [ ] Build and test the simulator
- [ ] Refine the controller UI based on testing
- [ ] Prepare the ESP32 code

### When Parts Arrive

- [ ] Test ESP32 works (connect to computer, run basic code)
- [ ] Test motor driver with the car's motors
- [ ] Wire everything together
- [ ] Flash the server code
- [ ] Mount electronics in car
- [ ] Configure WiFi credentials
- [ ] Test and play!

---

## Multiple Cars (Future)

When you're ready to add more cars:

- Each car gets unique mDNS name: `racecar1.local`, `racecar2.local`
- Each car has its own code
- Players join whichever car they want
- Same web app works for all cars

---

## Notes

- The existing car uses simple DC motors (not servos) - easier and cheaper
- No soldering strictly required - screw terminals and twist connections can work
- The car's existing battery box should power everything fine
- All software runs in any modern phone browser - no app installation needed
- Players stay connected to home WiFi and keep internet access

---

_Document created: RC Car Split-Control Project_  
_Status: Planning Complete - Ready for Simulator Build_
