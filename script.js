import { initializeApp } from "https://www.gstatic.com/firebasejs/10.12.0/firebase-app.js";
import { getFirestore, doc, onSnapshot } from "https://www.gstatic.com/firebasejs/10.12.0/firebase-firestore.js";
import { getAuth, signInAnonymously } from "https://www.gstatic.com/firebasejs/10.12.0/firebase-auth.js";

// --- Firebase Configuration ---
const firebaseConfig = {
  apiKey: "AIzaSyCOz-5yJsHnrTKDhNg1G2MuYHlIBz37Jnc",
  authDomain: "artemis-dfd2d.firebaseapp.com",
  projectId: "artemis-dfd2d",
  storageBucket: "artemis-dfd2d.firebasestorage.app",
  messagingSenderId: "766547272805",
  appId: "1:766547272805:web:fc5092a225de9e262e128c"
};

// Initialize Firebase
const app = initializeApp(firebaseConfig);
const db = getFirestore(app);
const auth = getAuth(app);

// Authenticate Anonymously
signInAnonymously(auth).catch((error) => {
    console.error("Auth failed:", error);
});

// --- Advanced Matrix Dashboard Engine ---

const canvas = document.getElementById('sparkline');
const ctx = canvas.getContext('2d');
let points = Array.from({length: 60}, () => 20);

function drawSparkline() {
    const rect = canvas.parentElement.getBoundingClientRect();
    canvas.width = rect.width - 24; 
    canvas.height = 50;
    ctx.clearRect(0, 0, canvas.width, canvas.height);
    const gradient = ctx.createLinearGradient(0, 0, canvas.width, 0);
    gradient.addColorStop(0, 'rgba(245, 158, 11, 0.2)');
    gradient.addColorStop(0.5, 'rgba(245, 158, 11, 1)');
    gradient.addColorStop(1, 'rgba(245, 158, 11, 0.5)');
    ctx.beginPath();
    ctx.strokeStyle = gradient;
    ctx.lineWidth = 2;
    ctx.lineJoin = 'round';
    ctx.lineCap = 'round';
    const step = canvas.width / (points.length - 1);
    ctx.moveTo(0, points[0]);
    for (let i = 1; i < points.length - 2; i++) {
        const xc = (i * step + (i + 1) * step) / 2;
        const yc = (points[i] + points[i + 1]) / 2;
        ctx.quadraticCurveTo(i * step, points[i], xc, yc);
    }
    ctx.quadraticCurveTo((points.length - 2) * step, points[points.length - 2], (points.length - 1) * step, points[points.length - 1]);
    ctx.stroke();
}

// --- Firestore Real-time Sync ---
const telemetryDoc = doc(db, 'telemetry', 'latest');
onSnapshot(telemetryDoc, (snapshot) => {
    const data = snapshot.data();
    if (data) {
        // Map Firestore fields (supporting both simple and doubleValue formats)
        const temp = data.temp;
        const x = data.x || 0;
        const y = data.y || 0;
        const z = data.z || 1;
        const isSecure = data.isSecure;
        const isOpened = data.isOpened;
        const uptime = data.uptime;
        const lastVib = data.lastVib;
        const water = data.water;

        if (temp !== undefined) document.getElementById('temp-field').innerText = Number(temp).toFixed(1);
        document.getElementById('axis-x').innerText = Number(x).toFixed(2);
        document.getElementById('axis-y').innerText = Number(y).toFixed(2);
        document.getElementById('axis-z').innerText = Number(z).toFixed(2);

        if (water !== undefined) {
            const waterStatusText = document.getElementById('water-status-text');
            const waterBar = document.getElementById('water-bar');
            if (water == 1) {
                waterStatusText.innerText = "FLOOD";
                waterStatusText.style.color = "var(--accent-danger)";
                waterBar.style.width = "100%";
                waterBar.style.backgroundColor = "var(--accent-danger)";
                waterBar.style.boxShadow = "0 0 15px var(--accent-danger)";
            } else {
                waterStatusText.innerText = "DRY";
                waterStatusText.style.color = "var(--accent-secondary)";
                waterBar.style.width = "10%";
                waterBar.style.backgroundColor = "var(--accent-primary)";
                waterBar.style.boxShadow = "0 0 10px var(--accent-primary)";
            }
        }

        const magnitude = Math.sqrt(x*x + y*y + z*z);
        points.shift();
        points.push(25 + (magnitude - 1) * 50);
        drawSparkline();

        const statusIndicator = document.querySelector('.status-indicator');
        const statusBadge = document.getElementById('main-status-badge');
        const statusLabel = document.getElementById('status-label');
        
        if (isSecure) {
            statusIndicator.innerText = "SYSTEM SECURED";
            statusIndicator.style.color = "var(--accent-secondary)";
            statusBadge.innerHTML = '<svg viewBox="0 0 24 24"><path d="M12 2L3 5v6c0 5.55 3.84 10.74 9 12 5.16-1.26 9-6.45 9-12V5l-9-4z"/></svg> SECURE';
            statusBadge.style.color = "var(--accent-secondary)";
            statusLabel.innerText = "ARTIFACT POSITIONED";
        } else if (isOpened) {
            statusIndicator.innerText = "SYSTEM ALERT";
            statusIndicator.style.color = "var(--accent-danger)";
            statusBadge.innerHTML = '<svg viewBox="0 0 24 24"><path d="M12 1L3 5v6c0 5.55 3.84 10.74 9 12 5.16-1.26 9-6.45 9-12V5l-9-4z"/></svg> RISEN';
            statusBadge.style.color = "var(--accent-danger)";
            statusLabel.innerText = "CRITICAL EVENT DETECTED";
        } else {
            statusIndicator.innerText = "SYSTEM OPERATIONAL";
            statusIndicator.style.color = "var(--accent-secondary)";
            statusBadge.innerHTML = '<svg viewBox="0 0 24 24"><path d="M12 1L3 5v6c0 5.55 3.84 10.74 9 12 5.16-1.26 9-6.45 9-12V5l-9-4z"/></svg> OPERATIONAL';
            statusBadge.style.color = "var(--accent-secondary)";
            statusLabel.innerText = "SYSTEM NOMINAL";
        }

        if (lastVib) {
            document.getElementById('timestamp-field').innerText = lastVib;
            if (lastVib.includes("FLOOD") || lastVib.includes("EARTHQUAKE")) {
                document.getElementById('timestamp-field').style.color = "var(--accent-danger)";
            } else {
                document.getElementById('timestamp-field').style.color = "var(--accent-primary)";
            }
        }
        if (uptime) document.getElementById('uptime-field').innerText = uptime;
        document.getElementById('connection-status').innerText = "LIVE";
    }
});

// --- UI Logic ---
function runBootSequence() {
    const cards = document.querySelectorAll('.card, .system-stable-bar, .geospatial-card');
    cards.forEach((card, index) => {
        card.style.opacity = '0';
        card.style.transform = 'translateY(20px)';
        setTimeout(() => {
            card.style.transition = 'all 0.6s cubic-bezier(0.23, 1, 0.32, 1)';
            card.style.opacity = '1';
            card.style.transform = 'translateY(0)';
        }, index * 100);
    });
}

window.addEventListener('resize', drawSparkline);
document.addEventListener('DOMContentLoaded', () => {
    runBootSequence();
    drawSparkline();
    setInterval(() => {
        const blocks = document.querySelectorAll('.block');
        const randomBlock = blocks[Math.floor(Math.random() * blocks.length)];
        randomBlock.classList.toggle('filled');
    }, 2000);
});
