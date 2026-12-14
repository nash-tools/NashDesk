package com.nashdesk.client

import android.content.Intent
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity

class MainActivity : AppCompatActivity() {

    private lateinit var prefs: PairingPrefs
    private lateinit var txtDiscoveredStatus: TextView
    private lateinit var listDiscoveredHosts: LinearLayout
    private lateinit var editHostIp: EditText

    private var nsdManager: NsdManager? = null
    private var discoveryListener: NsdManager.DiscoveryListener? = null
    private val discoveredMap = linkedMapOf<String, Pair<String, Int>>()
    private val handler = Handler(Looper.getMainLooper())
    private var autoConnectPending = false

    private val fallbackAutoConnect = Runnable {
        if (autoConnectPending && prefs.lastHostIp.isNotEmpty()) {
            autoConnectPending = false
            launchStream(prefs.lastHostIp, 48200)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        prefs = PairingPrefs(this)

        txtDiscoveredStatus = findViewById(R.id.txtDiscoveredStatus)
        listDiscoveredHosts = findViewById(R.id.listDiscoveredHosts)
        editHostIp = findViewById(R.id.editHostIp)

        if (prefs.lastHostIp.isNotEmpty()) {
            editHostIp.setText(prefs.lastHostIp)
        }

        // Auto-connect immediately on fresh launch when a host is discovered (or cached IP responds)
        autoConnectPending = true

        findViewById<Button>(R.id.btnConnect).setOnClickListener {
            autoConnectPending = false
            handler.removeCallbacks(fallbackAutoConnect)
            val ip = editHostIp.text.toString().trim()
            if (ip.isEmpty()) {
                Toast.makeText(this, "Waiting for host discovery or enter LAN IP", Toast.LENGTH_SHORT).show()
                return@setOnClickListener
            }
            launchStream(ip, 48200)
        }
    }

    override fun onResume() {
        super.onResume()
        startMdnsDiscovery()
        if (autoConnectPending && prefs.lastHostIp.isNotEmpty()) {
            handler.postDelayed(fallbackAutoConnect, 1500)
        }
    }

    override fun onPause() {
        handler.removeCallbacks(fallbackAutoConnect)
        stopMdnsDiscovery()
        super.onPause()
    }

    private fun launchStream(ip: String, port: Int) {
        prefs.lastHostIp = ip
        val intent = Intent(this, StreamActivity::class.java).apply {
            putExtra("host_ip", ip)
            putExtra("control_port", port)
        }
        startActivity(intent)
    }

    private fun startMdnsDiscovery() {
        stopMdnsDiscovery()
        val mgr = getSystemService(NSD_SERVICE) as? NsdManager ?: return
        nsdManager = mgr

        val listener = object : NsdManager.DiscoveryListener {
            override fun onDiscoveryStarted(serviceType: String) {
                runOnUiThread { txtDiscoveredStatus.text = "Auto-detecting NashDesk host (_nashdesk._tcp)..." }
            }

            override fun onServiceFound(serviceInfo: NsdServiceInfo) {
                mgr.resolveService(serviceInfo, object : NsdManager.ResolveListener {
                    override fun onResolveFailed(si: NsdServiceInfo, errorCode: Int) {}
                    override fun onServiceResolved(si: NsdServiceInfo) {
                        val hostAddr = si.host?.hostAddress ?: return
                        if (hostAddr.contains(':')) return // Prefer IPv4
                        val port = if (si.port > 0) si.port else 48200
                        runOnUiThread {
                            discoveredMap[si.serviceName] = hostAddr to port
                            editHostIp.setText(hostAddr)
                            rebuildDiscoveredButtons()
                            if (autoConnectPending) {
                                autoConnectPending = false
                                handler.removeCallbacks(fallbackAutoConnect)
                                launchStream(hostAddr, port)
                            }
                        }
                    }
                })
            }

            override fun onServiceLost(serviceInfo: NsdServiceInfo) {
                runOnUiThread {
                    discoveredMap.remove(serviceInfo.serviceName)
                    rebuildDiscoveredButtons()
                }
            }

            override fun onDiscoveryStopped(serviceType: String) {}
            override fun onStartDiscoveryFailed(serviceType: String, errorCode: Int) {
                runOnUiThread { txtDiscoveredStatus.text = "mDNS unavailable — tap Connect or enter IPv4" }
            }
            override fun onStopDiscoveryFailed(serviceType: String, errorCode: Int) {}
        }

        discoveryListener = listener
        try {
            mgr.discoverServices("_nashdesk._tcp.", NsdManager.PROTOCOL_DNS_SD, listener)
        } catch (_: Exception) {
            txtDiscoveredStatus.text = "mDNS unavailable — tap Connect or enter IPv4"
        }
    }

    private fun stopMdnsDiscovery() {
        val mgr = nsdManager ?: return
        val listener = discoveryListener ?: return
        try {
            mgr.stopServiceDiscovery(listener)
        } catch (_: Exception) {
        }
        discoveryListener = null
    }

    private fun rebuildDiscoveredButtons() {
        listDiscoveredHosts.removeAllViews()
        if (discoveredMap.isEmpty()) {
            txtDiscoveredStatus.text = "Scanning LAN (_nashdesk._tcp)... or tap Connect below"
            return
        }
        txtDiscoveredStatus.text = "Detected ${discoveredMap.size} NashDesk host(s):"
        for ((name, addrPort) in discoveredMap) {
            val btn = Button(this).apply {
                text = "$name (${addrPort.first}:${addrPort.second})"
                setOnClickListener {
                    autoConnectPending = false
                    handler.removeCallbacks(fallbackAutoConnect)
                    launchStream(addrPort.first, addrPort.second)
                }
            }
            listDiscoveredHosts.addView(btn)
        }
    }
}
