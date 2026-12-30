package com.cb.posturesense.app

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothProfile
import android.bluetooth.le.BluetoothLeScanner
import android.bluetooth.le.ScanCallback
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.content.Context
import android.content.pm.PackageManager
import android.os.Build
import android.os.Handler
import android.os.Looper
import androidx.core.content.ContextCompat
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import java.util.ArrayDeque
import java.util.UUID

enum class BleConnectionState {
    DISCONNECTED,
    SCANNING,
    CONNECTING,
    CONNECTED
}

class BlePostureManager(private val context: Context) {

    companion object {
        const val TARGET_DEVICE_NAME = "PostureMonitor-C3"

        val NUS_SERVICE_UUID: UUID = UUID.fromString("6E400001-B5A3-F393-E0A9-E50E24DCCA9E")
        val NUS_RX_UUID: UUID = UUID.fromString("6E400002-B5A3-F393-E0A9-E50E24DCCA9E")
        val NUS_TX_UUID: UUID = UUID.fromString("6E400003-B5A3-F393-E0A9-E50E24DCCA9E")
        val CCCD_UUID: UUID = UUID.fromString("00002902-0000-1000-8000-00805F9B34FB")

        private const val REQUESTED_MTU = 247
        private const val SCAN_TIMEOUT_MS = 12_000L
        private const val MAX_RX_BUFFER_LENGTH = 4096
    }

    private val bluetoothManager: BluetoothManager? =
        context.getSystemService(Context.BLUETOOTH_SERVICE) as? BluetoothManager
    private val bluetoothAdapter: BluetoothAdapter?
        get() = bluetoothManager?.adapter
    private val bleScanner: BluetoothLeScanner?
        get() = bluetoothAdapter?.bluetoothLeScanner

    private val mainHandler = Handler(Looper.getMainLooper())

    private var bluetoothGatt: BluetoothGatt? = null
    private var rxCharacteristic: BluetoothGattCharacteristic? = null
    private var txCharacteristic: BluetoothGattCharacteristic? = null
    private var isScanning = false

    // Synchronized line buffer for incoming TX fragments
    private val rxBufferLock = Any()
    private val rxLineBuffer = StringBuilder()

    // Synchronized write queue so consecutive GATT writes never collide
    private val writeLock = Any()
    private val writeQueue = ArrayDeque<ByteArray>()
    private var isWriting = false

    private val _connectionState = MutableStateFlow(BleConnectionState.DISCONNECTED)
    val connectionState: StateFlow<BleConnectionState> = _connectionState.asStateFlow()

    private val _incomingLines = MutableSharedFlow<String>(extraBufferCapacity = 64)
    val incomingLines: SharedFlow<String> = _incomingLines.asSharedFlow()

    private val _statusMessages = MutableSharedFlow<String>(extraBufferCapacity = 16)
    val statusMessages: SharedFlow<String> = _statusMessages.asSharedFlow()

    private val scanTimeoutRunnable = Runnable {
        if (isScanning) {
            stopScanInternal()
            _connectionState.value = BleConnectionState.DISCONNECTED
            _statusMessages.tryEmit("$TARGET_DEVICE_NAME not found. Make sure it is powered on.")
        }
    }

    fun hasBlePermissions(): Boolean {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            ContextCompat.checkSelfPermission(context, Manifest.permission.BLUETOOTH_SCAN) ==
                    PackageManager.PERMISSION_GRANTED &&
                    ContextCompat.checkSelfPermission(context, Manifest.permission.BLUETOOTH_CONNECT) ==
                    PackageManager.PERMISSION_GRANTED
        } else {
            ContextCompat.checkSelfPermission(context, Manifest.permission.ACCESS_FINE_LOCATION) ==
                    PackageManager.PERMISSION_GRANTED
        }
    }

    @SuppressLint("MissingPermission")
    fun startScanAndConnect() {
        if (!hasBlePermissions()) {
            _statusMessages.tryEmit("Bluetooth permissions are required.")
            return
        }

        val adapter = bluetoothAdapter
        if (adapter == null || !adapter.isEnabled) {
            _statusMessages.tryEmit("Please enable Bluetooth and try again.")
            return
        }

        val scanner = bleScanner
        if (scanner == null) {
            _statusMessages.tryEmit("BLE scanner is unavailable on this device.")
            return
        }

        disconnect()

        _connectionState.value = BleConnectionState.SCANNING
        isScanning = true

        val settings = ScanSettings.Builder()
            .setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY)
            .build()

        mainHandler.removeCallbacks(scanTimeoutRunnable)
        mainHandler.postDelayed(scanTimeoutRunnable, SCAN_TIMEOUT_MS)

        try {
            scanner.startScan(null, settings, scanCallback)
        } catch (e: SecurityException) {
            isScanning = false
            _connectionState.value = BleConnectionState.DISCONNECTED
            _statusMessages.tryEmit("Bluetooth scan permission denied.")
        }
    }

    @SuppressLint("MissingPermission")
    fun disconnect() {
        stopScanInternal()
        cleanupGatt()
        _connectionState.value = BleConnectionState.DISCONNECTED
    }

    fun sendCommand(command: String): Boolean {
        if (_connectionState.value != BleConnectionState.CONNECTED) {
            _statusMessages.tryEmit("Not connected to $TARGET_DEVICE_NAME.")
            return false
        }
        if (rxCharacteristic == null || bluetoothGatt == null) {
            _statusMessages.tryEmit("BLE UART write characteristic unavailable.")
            return false
        }

        val payload = "${command.trim()}\n".toByteArray(Charsets.UTF_8)
        enqueueWrite(payload)
        return true
    }

    fun release() {
        disconnect()
        mainHandler.removeCallbacksAndMessages(null)
    }

    @SuppressLint("MissingPermission")
    private fun stopScanInternal() {
        mainHandler.removeCallbacks(scanTimeoutRunnable)
        if (isScanning) {
            isScanning = false
            if (hasBlePermissions()) {
                try {
                    bleScanner?.stopScan(scanCallback)
                } catch (_: Exception) {
                }
            }
        }
    }

    @SuppressLint("MissingPermission")
    private fun connectToDevice(device: BluetoothDevice) {
        if (!hasBlePermissions()) return
        stopScanInternal()
        _connectionState.value = BleConnectionState.CONNECTING
        bluetoothGatt = device.connectGatt(
            context,
            false,
            gattCallback,
            BluetoothDevice.TRANSPORT_LE
        )
    }

    @SuppressLint("MissingPermission")
    private fun cleanupGatt() {
        synchronized(rxBufferLock) {
            rxLineBuffer.clear()
        }
        synchronized(writeLock) {
            writeQueue.clear()
            isWriting = false
        }
        rxCharacteristic = null
        txCharacteristic = null

        val gatt = bluetoothGatt
        bluetoothGatt = null
        if (gatt != null && hasBlePermissions()) {
            try {
                gatt.disconnect()
            } catch (_: Exception) {
            }
            try {
                gatt.close()
            } catch (_: Exception) {
            }
        }
    }

    private fun enqueueWrite(payload: ByteArray) {
        synchronized(writeLock) {
            writeQueue.addLast(payload)
            if (!isWriting) {
                drainNextWriteLocked()
            }
        }
    }

    @SuppressLint("MissingPermission")
    private fun drainNextWriteLocked() {
        val gatt = bluetoothGatt
        val rxChar = rxCharacteristic
        val next = writeQueue.pollFirst()

        if (gatt == null || rxChar == null || next == null || !hasBlePermissions()) {
            isWriting = false
            return
        }

        isWriting = true
        val supportsNoResponse =
            (rxChar.properties and BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE) != 0
        val writeType = if (supportsNoResponse) {
            BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE
        } else {
            BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT
        }

        val started = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            gatt.writeCharacteristic(rxChar, next, writeType) == BluetoothGatt.GATT_SUCCESS
        } else {
            @Suppress("DEPRECATION")
            rxChar.writeType = writeType
            @Suppress("DEPRECATION")
            rxChar.value = next
            @Suppress("DEPRECATION")
            gatt.writeCharacteristic(rxChar)
        }

        if (!started) {
            isWriting = false
            _statusMessages.tryEmit("Failed to send command over BLE.")
        }
    }

    private fun handleIncomingBytes(characteristicUuid: UUID, bytes: ByteArray) {
        if (characteristicUuid != NUS_TX_UUID || bytes.isEmpty()) return

        val chunk = String(bytes, Charsets.UTF_8)
        val completedLines = mutableListOf<String>()

        synchronized(rxBufferLock) {
            rxLineBuffer.append(chunk)
            if (rxLineBuffer.length > MAX_RX_BUFFER_LENGTH) {
                rxLineBuffer.clear()
                return
            }

            while (true) {
                val newlineIdx = rxLineBuffer.indexOf('\n')
                if (newlineIdx == -1) break
                val line = rxLineBuffer.substring(0, newlineIdx).trim()
                rxLineBuffer.delete(0, newlineIdx + 1)
                if (line.isNotEmpty()) {
                    completedLines.add(line)
                }
            }
        }

        completedLines.forEach { line ->
            _incomingLines.tryEmit(line)
        }
    }

    private val scanCallback = object : ScanCallback() {
        @SuppressLint("MissingPermission")
        override fun onScanResult(callbackType: Int, result: ScanResult) {
            if (!isScanning) return
            val deviceName = result.device?.name ?: result.scanRecord?.deviceName
            if (deviceName == TARGET_DEVICE_NAME) {
                connectToDevice(result.device)
            }
        }

        override fun onScanFailed(errorCode: Int) {
            stopScanInternal()
            _connectionState.value = BleConnectionState.DISCONNECTED
            _statusMessages.tryEmit("BLE scan failed (code $errorCode).")
        }
    }

    private val gattCallback = object : BluetoothGattCallback() {

        @SuppressLint("MissingPermission")
        override fun onConnectionStateChange(gatt: BluetoothGatt, status: Int, newState: Int) {
            if (status == BluetoothGatt.GATT_SUCCESS && newState == BluetoothProfile.STATE_CONNECTED) {
                // CRITICAL: Request larger MTU before service discovery so >60-byte telemetry lines do not truncate
                val mtuRequested = gatt.requestMtu(REQUESTED_MTU)
                if (!mtuRequested) {
                    gatt.discoverServices()
                }
            } else {
                cleanupGatt()
                _connectionState.value = BleConnectionState.DISCONNECTED
                if (status != BluetoothGatt.GATT_SUCCESS && status != 19 /* remote user terminated */) {
                    _statusMessages.tryEmit("Disconnected (GATT status $status).")
                }
            }
        }

        @SuppressLint("MissingPermission")
        override fun onMtuChanged(gatt: BluetoothGatt, mtu: Int, status: Int) {
            // Trigger service discovery only after MTU negotiation completes
            gatt.discoverServices()
        }

        @SuppressLint("MissingPermission")
        override fun onServicesDiscovered(gatt: BluetoothGatt, status: Int) {
            if (status != BluetoothGatt.GATT_SUCCESS) {
                _statusMessages.tryEmit("Service discovery failed (status $status).")
                disconnect()
                return
            }

            val nusService = gatt.getService(NUS_SERVICE_UUID)
            if (nusService == null) {
                _statusMessages.tryEmit("Nordic UART Service not found on device.")
                disconnect()
                return
            }

            rxCharacteristic = nusService.getCharacteristic(NUS_RX_UUID)
            txCharacteristic = nusService.getCharacteristic(NUS_TX_UUID)

            val txChar = txCharacteristic
            if (rxCharacteristic == null || txChar == null) {
                _statusMessages.tryEmit("NUS RX/TX characteristics missing.")
                disconnect()
                return
            }

            gatt.setCharacteristicNotification(txChar, true)
            val cccd = txChar.getDescriptor(CCCD_UUID)
            if (cccd == null) {
                _statusMessages.tryEmit("CCCD descriptor missing on TX characteristic.")
                disconnect()
                return
            }

            val descriptorWriteStarted = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                gatt.writeDescriptor(
                    cccd,
                    BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                ) == BluetoothGatt.GATT_SUCCESS
            } else {
                @Suppress("DEPRECATION")
                cccd.value = BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE
                @Suppress("DEPRECATION")
                gatt.writeDescriptor(cccd)
            }

            if (!descriptorWriteStarted) {
                _statusMessages.tryEmit("Failed to enable TX notifications.")
                disconnect()
            }
        }

        override fun onDescriptorWrite(
            gatt: BluetoothGatt,
            descriptor: BluetoothGattDescriptor,
            status: Int
        ) {
            if (descriptor.uuid == CCCD_UUID) {
                if (status == BluetoothGatt.GATT_SUCCESS) {
                    _connectionState.value = BleConnectionState.CONNECTED
                    _statusMessages.tryEmit("Connected to $TARGET_DEVICE_NAME")
                    // Immediately sync device state after TX notifications are active
                    sendCommand("GET_STATE")
                } else {
                    _statusMessages.tryEmit("Failed to subscribe to telemetry (status $status).")
                    disconnect()
                }
            }
        }

        // Android 13+ (API 33+) notification callback
        override fun onCharacteristicChanged(
            gatt: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            value: ByteArray
        ) {
            handleIncomingBytes(characteristic.uuid, value)
        }

        // Android 8–12 (API 26–32) notification callback
        @Deprecated("Deprecated in API 33")
        @Suppress("DEPRECATION")
        override fun onCharacteristicChanged(
            gatt: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic
        ) {
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.TIRAMISU) {
                characteristic.value?.let { bytes ->
                    handleIncomingBytes(characteristic.uuid, bytes)
                }
            }
        }

        override fun onCharacteristicWrite(
            gatt: BluetoothGatt,
            characteristic: BluetoothGattCharacteristic,
            status: Int
        ) {
            synchronized(writeLock) {
                drainNextWriteLocked()
            }
        }
    }
}