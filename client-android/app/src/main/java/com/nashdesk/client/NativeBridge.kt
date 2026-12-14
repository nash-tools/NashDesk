package com.nashdesk.client

object NativeBridge {
    init {
        System.loadLibrary("nashdesk_client")
    }

    interface SessionCallback {
        fun onTokenIssued(tokenId: ByteArray, tokenSecret: ByteArray)
        fun onDisconnected(reason: String)
        fun onClipboardReceived(format: Int, data: ByteArray)
    }

    external fun setSurface(surface: android.view.Surface?)

    external fun startSession(
        hostIp: String,
        controlPort: Int,
        deviceName: String,
        pinDigits: String,
        useToken: Boolean,
        tokenId: ByteArray?,
        tokenSecret: ByteArray?,
        callback: SessionCallback
    ): Boolean

    external fun stopSession()

    external fun sendTouchBatch(
        pointerIds: IntArray,
        actions: IntArray,
        normXs: FloatArray,
        normYs: FloatArray,
        pressures: IntArray
    )

    external fun sendUnicodeText(text: String)

    // eventType: 1 = VkDown, 2 = VkUp, 3 = VkTap
    external fun sendVirtualKey(vkCode: Int, modifiers: Int, eventType: Int)

    external fun sendMouseInput(
        dx: Int,
        dy: Int,
        wheelDelta: Int,
        hwheelDelta: Int,
        buttonFlags: Int,
        flags: Int
    )

    // format: 0 = Utf8Text, 1 = PngImage
    external fun sendClipboard(format: Int, data: ByteArray)

    external fun setOrientation(width: Int, height: Int, refreshHz: Int)

    external fun setBitrateBps(bitrateBps: Int)

    // [0]=connected, [1]=rxFps, [2]=decodeFps, [3]=rttUs, [4]=decodeUs,
    // [5]=hostEncodeUs, [6]=bitrateBps, [7]=pliCount, [8]=lastFrameRxMs
    external fun getStatsArray(): LongArray
}
