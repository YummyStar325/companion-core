/*
 * Arduino UNO R3：五个低电平触发继电器，控制一个气泵和四个电磁阀。
 * USB串口或HC-05蓝牙均可接收指令：输入1～5播放一次，输入0停泵并泄气。
 * USB串口9600波特率；HC-05接D10/D11，模块UART数据模式也须匹配BT_BAUD。
 * 蓝牙收到指令后回传ACK，开始播放回传START，整段结束回传DONE。
 * 1=喜悦，2=温暖，3=平淡（呼吸），4=悲伤，5=愤怒。
 * 三个气囊入口阀、公共排气阀都是常开阀：断电打开，通电关闭。
 *
 * 【经常修改的位置】下方“二、动作参数区”：充气、保持、放气、间隔、重复次数。
 * 所有以_MS结尾的时间，单位都是毫秒：1000毫秒=1秒，200毫秒=0.2秒。
 * 例如：把SAD_FILL_MS从100改成200，就是悲伤模式的A气囊充气0.2秒。
 * 修改后保存并重新上传到UNO，新的参数才会生效。
 *
 * 这是按时间控制的演示程序，尚未读取压力传感器，也没有气压阈值保护。
 * 延长充气时间不等于降低充气速度；实际鼓起程度需要结合气囊和气路实测。
 * 首次确认继电器与阀门动作时，先断开泵阀的12V负载电源。
 */
#include <Arduino.h>
#include <SoftwareSerial.h> // UNO使用软件串口接HC-05，USB串口仍可用于上传和调试。

// ==================== 一、接线与气囊编号 ====================
const uint8_t PUMP_PIN = 2;                    // D2 → 气泵继电器的IN口。
const uint8_t BRANCH_PINS[3] = {3, 4, 5};     // D3/D4/D5 → A/B/C入口阀继电器的IN口。
const uint8_t EXHAUST_PIN = 6;                // D6 → 公共排气阀继电器的IN口。
const uint8_t PRESSURE_OUT_PIN = 7;           // D7 → 压力模块OUT；本版暂不读取。
const uint8_t PRESSURE_SCK_PIN = 8;           // D8 → 压力模块SCK；本版固定输出低电平。
const bool BRANCH_NORMALLY_OPEN[3] = {true, true, true}; // A/B/C均为常开阀；true表示断电打开。
const bool EXHAUST_NORMALLY_OPEN = true;      // 公共排气阀也是常开阀。
const uint32_t SERIAL_BAUD = 9600;            // USB串口波特率；串口监视器要选同一个数值。
const uint8_t BT_RX_PIN = 10;                // UNO的接收脚D10 ← HC-05的TXD。
const uint8_t BT_TX_PIN = 11;                // UNO的发送脚D11 → 1k/2k分压 → HC-05的RXD，不能直接送5V信号。
const uint32_t BT_BAUD = 9600;               // 须与模块UART数据模式的波特率一致；兼容版以商家参数为准。
SoftwareSerial bluetooth(BT_RX_PIN, BT_TX_PIN); // 参数顺序是UNO接收脚、UNO发送脚。

// 下列编号表示“本步骤打开哪些气囊入口”；可用 | 把多个气囊组合起来。
const uint8_t NO_BAGS = 0x00;                 // 三个气囊入口全关，用于隔离保气。
const uint8_t BAG_A = 0x01;                   // 仅打开A入口（D3）。
const uint8_t BAG_B = 0x02;                   // 仅打开B入口（D4）。
const uint8_t BAG_C = 0x04;                   // 仅打开C入口（D5）。
const uint8_t ALL_BAGS = BAG_A | BAG_B | BAG_C; // 同时打开A、B、C入口。
// 组合例子：BAG_A | BAG_B 表示A+B；BAG_A | BAG_C 表示A+C。

// ==================== 二、动作参数区：主要修改这里 ====================
// 下面保留原来的全部时间数值；这些是试调起点，不代表压力百分比或安全气压。

// 【通用时间】每个充气动作都会先切换阀门，再启动气泵。
const uint16_t VALVE_SETTLE_MS = 100;         // 阀门切换后等待100毫秒，再开泵。
const uint16_t RESET_VENT_MS = 2000;          // 输入新模式后，先全部泄气2000毫秒，再开始动作。
const uint16_t END_VENT_MS = 2000;            // 模式结束前的全部泄气等待时间；结束后排气仍保持打开。

// 【1 喜悦】A充气→保持→放气→间隔，再轮到B、C；整套顺序重复指定轮数。
const uint8_t JOY_ROUNDS = 3;                 // A→B→C算一轮；现在做3轮。
const uint16_t JOY_FILL_MS = 250;             // 每个气囊每次开泵充气250毫秒（A/B/C相同）。
const uint16_t JOY_HOLD_MS = 80;              // 每次充气后，停泵并关闭排气，保持80毫秒。
const uint16_t JOY_VENT_MS = 300;             // 每个气囊放气300毫秒。
const uint16_t JOY_GAP_MS = 100;              // 本气囊放气后，等待100毫秒，再处理下一个气囊。

// 【2 温暖】A先充、B再充、C最后充；已充的气囊隔离，最后三个一起保持。
const uint16_t WARM_FILL_MS = 150;            // A/B/C各自开泵充气150毫秒。
const uint16_t WARM_STEP_HOLD_MS = 350;       // 每个气囊充完后等待350毫秒，再处理下一个。
const uint16_t WARM_ALL_HOLD_MS = 1800;       // 全部充完，关闭三个入口，隔离保气1800毫秒。
// 温暖最后的放气等待时间使用上面的END_VENT_MS。

// 【3 平淡（呼吸）】A→B→C依次充气、保持、放气；较长停留和间隔形成舒缓节奏。
// 与喜悦区分：每次充气更短，保持/放气/间隔更长，重复轮数更少。
// 这里调节的是动作节奏；真正缓慢的鼓起/回落仍取决于气路流量，不能靠延长时间保证。
const uint8_t CALM_ROUNDS = 2;                // A→B→C算一轮；呼吸动作重复2轮，然后全部泄气结束。
const uint16_t CALM_FILL_MS = 180;            // 每囊开泵充气180毫秒；比当前喜悦的250毫秒短。
const uint16_t CALM_HOLD_MS = 900;            // 每囊充完停泵保持900毫秒，拉开呼吸节奏。
const uint16_t CALM_VENT_MS = 1500;           // 当前气囊接通排气1500毫秒，留出回落时间。
const uint16_t CALM_GAP_MS = 600;             // 回落后间隔600毫秒，再换下一个气囊。
// 当前每囊节拍约3.28秒；两轮动作加结尾泄气约21.68秒，不含开头2秒准备泄气。

// 【4 悲伤（抽噎）】仅A动作；每轮先长保持一次，再接4次短促充放气，共3轮。
const uint8_t SAD_BAGS = BAG_A;               // 选A；若以后改成B，写BAG_B；选A+B，写BAG_A | BAG_B。
const uint8_t SAD_ROUNDS = 3;                 // “长保持一次+短促抽噎4次”算一整轮，连续做3轮。
const uint16_t SAD_FILL_MS = 200;             // 每轮开头：充气200毫秒。
const uint16_t SAD_HOLD_MS = 2200;            // 每轮开头：充完停泵，保持2200毫秒。
const uint16_t SAD_VENT_MS = 300;             // 每轮开头：打开排气，放气300毫秒。
const uint16_t SAD_GAP_MS = 100;              // 上述放气后间隔100毫秒，再接下面的4次短促动作。
const uint8_t SAD_SOB_COUNT = 4;              // 每轮短促充放气的次数；3轮一共有12次短促动作。
const uint16_t SAD_SOB_FILL_MS = 250;         // 每次短促动作：开泵充气250毫秒，不加保持段。
const uint16_t SAD_SOB_VENT_MS = 100;         // 每次短促动作：充完立即停泵、打开排气，放气100毫秒。
// 每次开泵前仍等待VALVE_SETTLE_MS（当前100毫秒），让阀门先到位。
// 4次短促动作结束后直接进入下一轮；轮与轮之间不额外添加停顿。
// 当前3轮动作加结尾泄气约16.1秒，不含开头2秒准备泄气。
// 放气时间是阀门打开的等待时间，不会直接调节放气速度；慢回落需气路限流配合。

// 【5 愤怒】A+B+C同时充气→保持→同时放气；按指定次数重复。
const uint8_t ANGER_BAGS = ALL_BAGS;          // 同时动作的组合；也可写BAG_A | BAG_C等。
const uint8_t ANGER_ROUNDS = 3;               // 重复3次。
const uint16_t ANGER_FILL_MS = 300;           // 每次同时给选中的气囊充气300毫秒。
const uint16_t ANGER_HOLD_MS = 180;           // 每次充完保持180毫秒。
const uint16_t ANGER_VENT_MS = 650;           // 每次一起放气650毫秒，再进入下一次。

// 【软件超时限制】不是气压保护；通常先保留这两个数值。
const uint16_t MAX_PUMP_ON_MS = 500;          // 连续开泵达到500毫秒就强制停止；各充气时长应小于此值。
const uint32_t MAX_RUN_MS = 30000UL;          // 整段模式达到30000毫秒（30秒）就停止并泄气。
// 增加重复次数/保持时长时，也要考虑整段是否超过30秒及下方MAX_STEPS的容量。

// ==================== 三、动作步骤与运行状态 ====================
// 以下通常不用修改。一个Step代表“用指定的气路状态保持若干毫秒”。

struct Step {
  uint16_t ms;             // 本步骤持续时间，单位毫秒。
  uint8_t openBags;        // 本步骤打开的气囊入口：A=1、B=2、C=4，组合时相加或使用 |。
  bool pump;               // true=开泵，false=停泵。
  bool exhaustOpen;        // true=打开公共排气，false=关闭公共排气。
};
const uint8_t MAX_STEPS = 60; // 最多存60步；重复次数过多导致超出时，会拒绝运行该模式。
Step steps[MAX_STEPS];       // 存放当前模式的全部步骤。
uint8_t stepCount = 0;       // 当前模式一共有多少步。
uint8_t stepIndex = 0;       // 当前正在执行第几步（从0开始）。
bool playing = false;       // 是否正在播放情绪动作。
bool resetting = false;     // 是否正在执行开始前的全部泄气。
bool pumpOn = false;        // 记录气泵当前是否开启。
uint8_t pendingMode = 0;    // 泄气后准备执行的模式；0表示只停止。
uint32_t stepStarted = 0;   // 本步骤开始的时间。
uint32_t resetStarted = 0;  // 开始前泄气的起始时间。
uint32_t runStarted = 0;    // 整段情绪动作的起始时间。
uint32_t pumpStarted = 0;   // 本次连续开泵的起始时间。
bool bluetoothHelpPending = false; // 蓝牙请求帮助时，等停泵阶段再发送较长文字。

// ==================== 四、底层开关控制 ====================
void relayPower(uint8_t pin, bool energized) {
  digitalWrite(pin, energized ? LOW : HIGH); // 低电平继电器：LOW吸合供电，HIGH断开。
}

void setPump(bool on) {
  if (on && !pumpOn) pumpStarted = millis(); // 从停泵变为开泵时，开始计连续运行时间。
  relayPower(PUMP_PIN, on);                 // 气泵继电器吸合时，气泵得到负载电源。
  pumpOn = on;                             // 更新气泵状态记录。
}

void setBranch(uint8_t i, bool open) {
  // i=0/1/2对应A/B/C。常开阀需要“通电关闭、断电打开”，所以这里自动反转。
  const bool energize = BRANCH_NORMALLY_OPEN[i] ? !open : open;
  relayPower(BRANCH_PINS[i], energize);
}

void setExhaust(bool open) {
  // 与入口阀同理：open=true表示实际气路打开，而不是继电器吸合。
  const bool energize = EXHAUST_NORMALLY_OPEN ? !open : open;
  relayPower(EXHAUST_PIN, energize);
}

void ventAll() {
  setPump(false); // 先停泵，再开排气。
  setExhaust(true); // 打开公共排气阀。
  for (uint8_t i = 0; i < 3; ++i) setBranch(i, true); // 三个入口一起打开，使三囊都可泄气。
}

// 往步骤表里添加一步。调用顺序：时间、打开哪些气囊、是否开泵、是否打开排气。
// 例：addStep(1500, BAG_A, false, true) = 仅A接通排气，停泵，等待1.5秒。
bool addStep(uint16_t ms, uint8_t bags, bool pump, bool exhaust) {
  if (stepCount >= MAX_STEPS || bags > ALL_BAGS ||
      (pump && (bags == 0 || exhaust || ms > MAX_PUMP_ON_MS))) {
    return false; // 容量不足、气路参数错误或充气超出限制时，不添加步骤。
  }
  steps[stepCount++] = {ms, bags, pump, exhaust};
  return true;
}

// 添加“切换阀门→充气→停泵保持”三步。参数：气囊组合、充气毫秒数、保持毫秒数。
bool fillBag(uint8_t bags, uint16_t fillMs, uint16_t holdMs) {
  // 保持期间选中气囊的入口仍打开、公共排气关闭；泵侧需要止回阀防止倒流。
  return addStep(VALVE_SETTLE_MS, bags, false, false) && // 先关排气并选通气囊，等待阀门到位。
         addStep(fillMs, bags, true, false) &&         // 开泵充气，持续fillMs毫秒。
         addStep(holdMs, bags, false, false);          // 停泵保气，持续holdMs毫秒。
}

// ==================== 五、五种情绪的动作组合 ====================
// 时间都引用上方参数区。只有想改动作顺序时，才需要修改这里。
// ok &= 的意思是记录步骤是否添加成功；只要有一步失败，整个模式就不会启动。
bool buildMode(uint8_t mode) {
  stepCount = 0; // 清空上一种模式的步骤数量。
  bool ok = true;
  switch (mode) {
    case 1: // 输入1：喜悦，A→B→C依次鼓起和回落。
      for (uint8_t round = 0; round < JOY_ROUNDS; ++round) { // 控制整轮重复次数。
        for (uint8_t bag = 0; bag < 3; ++bag) { // 按A、B、C的顺序，依次处理三个气囊。
          const uint8_t mask = 1U << bag; // 分别得到BAG_A、BAG_B、BAG_C。
          ok &= fillBag(mask, JOY_FILL_MS, JOY_HOLD_MS); // 当前气囊充气，然后停泵保持。
          ok &= addStep(JOY_VENT_MS, mask, false, true); // 当前气囊接通排气，回落。
          ok &= addStep(JOY_GAP_MS, NO_BAGS, false, true); // 关闭三个入口，间隔后换下一个。
        }
      }
      break;
    case 2: // 输入2：温暖，A→B→C依次累积充气，最后一起保持。
      for (uint8_t bag = 0; bag < 3; ++bag) {
        // 选通下一个气囊时，其他气囊入口会关闭，已充好的气囊就被隔离。
        ok &= fillBag(1U << bag, WARM_FILL_MS, WARM_STEP_HOLD_MS);
      }
      ok &= addStep(WARM_ALL_HOLD_MS, NO_BAGS, false, false); // 三个入口及排气全关，隔离保持。
      break;
    case 3: // 输入3：平淡（呼吸），A→B→C依次起伏，节奏比喜悦舒缓。
      for (uint8_t round = 0; round < CALM_ROUNDS; ++round) { // 重复指定轮数。
        for (uint8_t bag = 0; bag < 3; ++bag) { // 顺序为A、B、C，每次只给一个气囊充气。
          const uint8_t mask = 1U << bag;
          ok &= fillBag(mask, CALM_FILL_MS, CALM_HOLD_MS); // 充气后长一些保持，形成停留。
          ok &= addStep(CALM_VENT_MS, mask, false, true); // 只让当前气囊接通排气、回落。
          ok &= addStep(CALM_GAP_MS, NO_BAGS, false, true); // 停顿后再轮到下一个气囊。
        }
      }
      break;
    case 4: // 输入4：悲伤抽噎，每轮“长保持一次+短促4次”，整轮重复3轮。
      for (uint8_t round = 0; round < SAD_ROUNDS; ++round) { // 控制整轮抽噎的次数。
        ok &= fillBag(SAD_BAGS, SAD_FILL_MS, SAD_HOLD_MS); // 先A充气200毫秒，再保持2200毫秒。
        ok &= addStep(SAD_VENT_MS, SAD_BAGS, false, true); // A接通排气，放气300毫秒。
        ok &= addStep(SAD_GAP_MS, NO_BAGS, false, true); // 间隔100毫秒，随后开始短促抽噎。
        for (uint8_t sob = 0; sob < SAD_SOB_COUNT; ++sob) { // 每轮追加4次短促充放气。
          ok &= addStep(VALVE_SETTLE_MS, SAD_BAGS, false, false); // 先停泵、关排气，等待阀门到位。
          ok &= addStep(SAD_SOB_FILL_MS, SAD_BAGS, true, false); // A充气250毫秒。
          ok &= addStep(SAD_SOB_VENT_MS, SAD_BAGS, false, true); // 不加保持，立即转为放气100毫秒。
        }
      }
      break;
    case 5: // 输入5：愤怒，目前A+B+C同时鼓起、同时回落。
      for (uint8_t round = 0; round < ANGER_ROUNDS; ++round) { // 控制重复次数。
        ok &= fillBag(ANGER_BAGS, ANGER_FILL_MS, ANGER_HOLD_MS); // 组合一起充气、保持。
        ok &= addStep(ANGER_VENT_MS, ANGER_BAGS, false, true); // 组合一起放气。
      }
      break;
    default:
      return false; // 不接受1～5以外的模式编号。
  }
  ok &= addStep(END_VENT_MS, ALL_BAGS, false, true); // 五种模式动作结束后，统一全部泄气。
  return ok;
}

// ==================== 六、执行步骤与接收串口命令 ====================
void startStep() {
  const Step &s = steps[stepIndex]; // 取出当前步骤。
  if (!s.pump) setPump(false); // 非充气步骤，先停泵，再切换阀门。
  setExhaust(s.exhaustOpen);   // 设置公共排气阀。
  for (uint8_t i = 0; i < 3; ++i) setBranch(i, s.openBags & (1U << i)); // 设置A/B/C入口。
  if (s.pump) setPump(true);   // 充气前已有等待阀门到位的步骤，这里正式开泵。
  stepStarted = millis();     // 记录本步骤开始时间。
}

void beginReset(uint8_t mode) {
  playing = false;            // 取消正在播放的旧模式。
  pendingMode = mode;         // 记住待执行的新模式；0表示只停止。
  ventAll();                 // 立即停泵并全部泄气。
  resetting = true;           // 进入开始前的泄气等待阶段。
  resetStarted = millis();   // 开始计时RESET_VENT_MS。
  Serial.print(F("VENT / pending mode: "));
  Serial.println(mode);
  // 回执在停泵后发送，避免软件串口发送占用充气步骤的时间。
  // ACK只表示指令已收到；START才表示开始动作，DONE表示整段动作结束。
  bluetooth.print(F("ACK "));
  bluetooth.println(mode);
}

void showHelp() {
  // 串口提示沿用英文；对应中文含义见文件开头，动作参数见上方第二部分。
  Serial.println(F("1=JOY 2=WARMTH 3=CALM_BREATH 4=SADNESS 5=ANGER"));
  Serial.println(F("0=STOP+VENT; ?=HELP. USB 9600; BT on D10/D11."));
  Serial.println(F("Timed demo, NOT pressure controlled. BT baud: see BT_BAUD."));
}

// USB与蓝牙共用同一套数字指令；只发送0～5加可选换行，不要发送整段聊天文本/JSON。
void readCommands(Stream &input, int8_t &request, bool &stopRequested, bool fromBluetooth) {
  while (input.available()) {
    const char c = input.read();
    if (c == '0') stopRequested = true; // 两个通道中只要收到0，就优先取消动作。
    else if (c >= '1' && c <= '5') request = c - '0';
    else if (c == '?' || c == 'h' || c == 'H') {
      if (fromBluetooth) bluetoothHelpPending = true;
      else showHelp();
    }
    // 忽略回车、换行和其他字符；网页发送"4\n"也可识别。
  }
}

void setup() {
  // 上电只执行一次。先写HIGH再设输出，减少低电平继电器初始化时误吸合。
  // 这不能保证复位/启动期间引脚处于高阻态时的实际电平。
  for (uint8_t pin = 2; pin <= 6; ++pin) {
    digitalWrite(pin, HIGH); // HIGH=继电器不吸合。
    pinMode(pin, OUTPUT);    // D2～D6设为输出口。
  }
  // 压力模块芯片协议尚未确认，本版只固定时钟脚，不读取或计算压力。
  digitalWrite(PRESSURE_SCK_PIN, LOW);
  pinMode(PRESSURE_SCK_PIN, OUTPUT);
  pinMode(PRESSURE_OUT_PIN, INPUT);
  Serial.begin(SERIAL_BAUD); // 打开USB串口。
  bluetooth.begin(BT_BAUD);  // 打开HC-05的UART串口，随后同时监听USB和蓝牙。
  ventAll();                // 默认停泵、全部泄气，不自动播放情绪。
  showHelp();               // 打印可输入的命令。
  bluetooth.println(F("READY")); // 若蓝牙此时尚未连接，电脑可能收不到；连接后可发送?查询帮助。
}

void loop() {
  // 持续循环，不使用delay()阻塞等待，因此动作中也能读取新的串口命令。
  // 同一轮读取USB和蓝牙：只要有0就优先停止，否则采用最后读到的1～5。
  int8_t request = -1;       // -1表示这一轮还没收到新的模式。
  bool stopRequested = false;
  readCommands(Serial, request, stopRequested, false);    // 先读USB串口。
  readCommands(bluetooth, request, stopRequested, true);  // 再读D10/D11的蓝牙串口。
  if (stopRequested) beginReset(0);
  else if (request >= 1) beginReset(request);

  const uint32_t now = millis(); // UNO自启动以来的毫秒数，用来判断动作时间是否到达。
  // 连续开泵时间过长：马上停泵并泄气。
  if (pumpOn && (uint32_t)(now - pumpStarted) >= MAX_PUMP_ON_MS) {
    beginReset(0);
    Serial.println(F("FAULT: continuous pump timeout; stopped and venting."));
    bluetooth.println(F("FAULT pump_timeout"));
    return;
  }
  // 整段播放时间过长：同样停止；防止修改参数后整段长时间运行。
  if (playing && (uint32_t)(now - runStarted) >= MAX_RUN_MS) {
    beginReset(0);
    Serial.println(F("FAULT: sequence timeout; stopped and venting."));
    bluetooth.println(F("FAULT sequence_timeout"));
    return;
  }
  if (bluetoothHelpPending && !pumpOn) { // 软件串口发文字时会占用时间，帮助信息只在停泵阶段发送。
    bluetoothHelpPending = false;
    bluetooth.println(F("0=STOP;1=JOY;2=WARMTH;3=CALM;4=SADNESS;5=ANGER"));
  }
  if (resetting) { // 等待开始前的全部泄气完成。
    if ((uint32_t)(now - resetStarted) < RESET_VENT_MS) return;
    resetting = false;
    if (!pendingMode) { // 输入的是0，只停止，不播放新模式。
      Serial.println(F("STOPPED: pump off; all air paths open."));
      bluetooth.println(F("STOPPED"));
      return;
    }
    const uint8_t mode = pendingMode;
    pendingMode = 0;
    if (!buildMode(mode)) { // 生成步骤；参数不合规或步骤太多时，放弃执行。
      ventAll();
      Serial.println(F("FAULT: invalid sequence."));
      bluetooth.println(F("FAULT invalid_sequence"));
      return;
    }
    Serial.print(F("START mode "));
    Serial.println(mode);
    bluetooth.print(F("START ")); // 尚未开泵，在这里回传本次开始执行的模式。
    bluetooth.println(mode);
    if (!stepCount) { // 若没有可执行步骤，保持停泵和全部泄气。
      ventAll();
      Serial.println(F("IDLE: no steps; pump off and venting."));
      bluetooth.println(F("IDLE"));
      return;
    }
    stepIndex = 0; // 从第一步开始。
    runStarted = millis();
    playing = true;
    startStep();
    return;
  }
  if (playing && (uint32_t)(now - stepStarted) >= steps[stepIndex].ms) { // 当前步骤到时。
    if (++stepIndex < stepCount) startStep(); // 还有下一步，就执行下一步。
    else {
      playing = false;
      ventAll(); // 全部步骤结束：停泵，所有气路保持打开泄气。
      Serial.println(F("DONE: pump off; all air paths open."));
      bluetooth.println(F("DONE")); // 电脑网页现有串口日志会显示这条回传。
    }
  }
}
