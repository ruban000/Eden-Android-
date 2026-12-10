// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

package org.yuzu.yuzu_emu

import android.os.HandlerThread
import android.os.MessageQueue.OnFileDescriptorEventListener
import android.os.ParcelFileDescriptor
import android.os.RemoteException
import android.system.Os
import android.util.Log
import java.io.FileDescriptor

object Backend : HandlerThread("Backend"), OnFileDescriptorEventListener {

    lateinit var stub: BackendApi private set

    private val threadGroup = ThreadGroup("Backend")

    private val frontend = Frontend()

    private val dispatcher = FrontendDispatcher(frontend)

    private val messageFd = ThreadLocal<ParcelFileDescriptor>()

    private lateinit var fileDescriptorFd: ParcelFileDescriptor

    private lateinit var vibratorFd: ParcelFileDescriptor

    private lateinit var presentFd: ParcelFileDescriptor

    fun sendFileDescriptor(fd: ParcelFileDescriptor) {
        nativeSendFileDescriptor(fileDescriptorFd.fd, fd.fd)
    }

    override fun onFileDescriptorEvents(fd: FileDescriptor, events: Int): Int {
        try {
            when (fd) {
                fileDescriptorFd.fileDescriptor -> {
                    val nativeFd = nativeRecvFileDescriptor(fileDescriptorFd.fd)
                    if (nativeFd < 0) {
                        YuzuApplication.application.exit()
                        return -1
                    }
                    val newFd = ParcelFileDescriptor.fromFd(nativeFd)
                    Thread(threadGroup) {
                        this.messageFd.set(newFd)
                        try {
                            serveCalls(newFd.fd)
                        } catch (e: RemoteException) {
                            e.printStackTrace()
                        }
                    }.start()
                }

                vibratorFd.fileDescriptor -> {
                    val buffer = ByteArray(8)
                    Os.read(vibratorFd.fileDescriptor, buffer, 0, buffer.size)
                    val minTime = buffer[0].toUInt().or(buffer[1].toUInt().shl(8))
                    val maxTime = buffer[2].toUInt().or(buffer[3].toUInt().shl(8))
                    val minAmplitude = buffer[4].toUInt()
                    val maxAmplitude = buffer[6].toUInt()
                    YuzuApplication.application.vibrate(
                        ((minTime + maxTime).shr(1)).toLong(),
                        (minAmplitude + maxAmplitude).shr(1).toInt()
                    )
                }
            }
        } catch (e: Exception) {
            e.printStackTrace()
        } finally {
            looper.queue.addOnFileDescriptorEventListener(fd, events, this)
        }
        return 0
    }

    override fun onLooperPrepared() {
        val events = OnFileDescriptorEventListener.EVENT_INPUT
        val queue = this.looper.queue
        queue.addOnFileDescriptorEventListener(fileDescriptorFd.fileDescriptor, events, this)
        queue.addOnFileDescriptorEventListener(vibratorFd.fileDescriptor, events, this)
    }

    // Accepts calls from the backend on one of its per-thread sockets and
    // answers them with the frontend dispatcher.
    @kotlin.Throws(RemoteException::class)
    private fun serveCalls(fd: Int) {
        while (true) {
            val header = IntArray(2)
            val payload = nativeRecvMessage(fd, header)
            val code = header[0]
            if (code < 0) return
            if (code == 0) throw RemoteException("Backend disconnected")
            nativeSendMessage(fd, -code, dispatcher.dispatch(code, payload ?: ByteArray(0)))
        }
    }

    // Issues one backend call and blocks until its reply arrives. Calls from
    // the backend that arrive while waiting are served inline.
    @kotlin.Throws(RemoteException::class)
    fun transact(method: Int, request: ByteArray): ByteArray {
        val fd = messageFd.get()?.fd ?: let {
            val ret = arrayOf(ByteArray(0))
            NativeLibrary.postToMainLooper {
                ret[0] = transact(method, request)
            }
            return ret[0]
        }
        nativeSendMessage(fd, method, request)
        while (true) {
            val header = IntArray(2)
            val payload = nativeRecvMessage(fd, header)
            val code = header[0]
            if (code < 0) {
                if (code == -method) {
                    return payload ?: ByteArray(0)
                }
                throw RemoteException("Unexpected reply code $code")
            }
            if (code == 0) throw RemoteException("Backend disconnected")
            nativeSendMessage(fd, -code, dispatcher.dispatch(code, payload ?: ByteArray(0)))
        }
    }

    fun initialize(fd: ParcelFileDescriptor): Backend {
        this.fileDescriptorFd = fd
        this.vibratorFd = ParcelFileDescriptor.fromFd(nativeRecvFileDescriptor(fd.fd))
        this.presentFd = ParcelFileDescriptor.fromFd(nativeRecvFileDescriptor(fd.fd))
        Log.i(
            "EdenFront",
            "backend fds: vibrator=${vibratorFd.fd} present=${presentFd.fd}"
        )
        nativeStartPresent(presentFd.fd)
        this.stub = BackendApi { method, request -> transact(method, request) }
        return this
    }

    fun handleException(e: Exception) {
        e.printStackTrace()
        NativeLibrary.stopMainLooper(-1)
        YuzuApplication.application.exit()
    }
}
