from flask import Flask, request, jsonify, render_template, redirect, url_for, session, flash
from flask_sqlalchemy import SQLAlchemy
from werkzeug.security import generate_password_hash, check_password_hash
from datetime import datetime, timedelta
from functools import wraps
import os
import secrets

app = Flask(__name__)
app.config['SECRET_KEY'] = os.environ.get('SECRET_KEY', secrets.token_hex(32))
app.config['SQLALCHEMY_DATABASE_URI'] = os.environ.get('DATABASE_URL', 'sqlite:///greenhouse.db')
app.config['SQLALCHEMY_TRACK_MODIFICATIONS'] = False

# Fix postgres URL for SQLAlchemy
if app.config['SQLALCHEMY_DATABASE_URI'].startswith('postgres://'):
    app.config['SQLALCHEMY_DATABASE_URI'] = app.config['SQLALCHEMY_DATABASE_URI'].replace('postgres://', 'postgresql://', 1)

db = SQLAlchemy(app)

# ─── Models ──────────────────────────────────────────────
class User(db.Model):
    id = db.Column(db.Integer, primary_key=True)
    username = db.Column(db.String(80), unique=True, nullable=False)
    email = db.Column(db.String(120), unique=True, nullable=False)
    password_hash = db.Column(db.String(256), nullable=False)
    created_at = db.Column(db.DateTime, default=datetime.utcnow)
    api_key = db.Column(db.String(64), unique=True, nullable=False)
    records = db.relationship('SensorRecord', backref='user', lazy=True)

    def set_password(self, password):
        self.password_hash = generate_password_hash(password)

    def check_password(self, password):
        return check_password_hash(self.password_hash, password)


class SensorRecord(db.Model):
    id = db.Column(db.Integer, primary_key=True)
    user_id = db.Column(db.Integer, db.ForeignKey('user.id'), nullable=False)
    temperature = db.Column(db.Float, nullable=False)
    humidity = db.Column(db.Float, nullable=False)
    soil_moisture = db.Column(db.Integer, nullable=False)   # raw ADC 0-1023
    soil_status = db.Column(db.String(20), nullable=False)  # "Wet","Moist","Dry"
    temp_alert = db.Column(db.Boolean, default=False)
    soil_alert = db.Column(db.Boolean, default=False)
    timestamp = db.Column(db.DateTime, default=datetime.utcnow)


# ─── Auth decorator ───────────────────────────────────────
def login_required(f):
    @wraps(f)
    def decorated(*args, **kwargs):
        if 'user_id' not in session:
            return redirect(url_for('login'))
        return f(*args, **kwargs)
    return decorated


# ─── Web Routes ──────────────────────────────────────────
@app.route('/')
def index():
    if 'user_id' in session:
        return redirect(url_for('dashboard'))
    return redirect(url_for('login'))


@app.route('/register', methods=['GET', 'POST'])
def register():
    if request.method == 'POST':
        username = request.form.get('username', '').strip()
        email = request.form.get('email', '').strip()
        password = request.form.get('password', '')
        confirm = request.form.get('confirm_password', '')

        if not all([username, email, password, confirm]):
            flash('All fields are required.', 'error')
        elif password != confirm:
            flash('Passwords do not match.', 'error')
        elif len(password) < 6:
            flash('Password must be at least 6 characters.', 'error')
        elif User.query.filter_by(username=username).first():
            flash('Username already taken.', 'error')
        elif User.query.filter_by(email=email).first():
            flash('Email already registered.', 'error')
        else:
            user = User(username=username, email=email, api_key=secrets.token_hex(16))
            user.set_password(password)
            db.session.add(user)
            db.session.commit()
            flash('Account created! Please log in.', 'success')
            return redirect(url_for('login'))
    return render_template('register.html')


@app.route('/login', methods=['GET', 'POST'])
def login():
    if request.method == 'POST':
        username = request.form.get('username', '').strip()
        password = request.form.get('password', '')
        user = User.query.filter_by(username=username).first()
        if user and user.check_password(password):
            session['user_id'] = user.id
            session['username'] = user.username
            return redirect(url_for('dashboard'))
        flash('Invalid username or password.', 'error')
    return render_template('login.html')


@app.route('/logout')
def logout():
    session.clear()
    return redirect(url_for('login'))


@app.route('/dashboard')
@login_required
def dashboard():
    user = User.query.get(session['user_id'])
    latest = SensorRecord.query.filter_by(user_id=user.id)\
        .order_by(SensorRecord.timestamp.desc()).first()
    # Last 20 for chart
    recent = SensorRecord.query.filter_by(user_id=user.id)\
        .order_by(SensorRecord.timestamp.desc()).limit(20).all()
    recent.reverse()
    return render_template('dashboard.html', user=user, latest=latest, recent=recent)


@app.route('/records')
@login_required
def records():
    page = request.args.get('page', 1, type=int)
    per_page = 20
    pagination = SensorRecord.query.filter_by(user_id=session['user_id'])\
        .order_by(SensorRecord.timestamp.desc())\
        .paginate(page=page, per_page=per_page, error_out=False)
    return render_template('records.html', pagination=pagination)


# ─── ESP8266 API ──────────────────────────────────────────
@app.route('/api/data', methods=['POST'])
def api_data():
    api_key = request.headers.get('X-API-Key') or request.json.get('api_key')
    if not api_key:
        return jsonify({'error': 'Missing API key'}), 401

    user = User.query.filter_by(api_key=api_key).first()
    if not user:
        return jsonify({'error': 'Invalid API key'}), 403

    data = request.get_json()
    if not data:
        return jsonify({'error': 'No JSON body'}), 400

    try:
        temp = float(data['temperature'])
        hum = float(data['humidity'])
        soil_raw = int(data['soil_moisture'])
    except (KeyError, ValueError) as e:
        return jsonify({'error': f'Invalid data: {e}'}), 400

    # Determine soil status (1023 = dry, 0 = wet for resistive sensor)
    if soil_raw > 700:
        soil_status = 'Dry'
        soil_alert = True
    elif soil_raw > 400:
        soil_status = 'Moist'
        soil_alert = False
    else:
        soil_status = 'Wet'
        soil_alert = False

    temp_alert = temp > 35.0

    record = SensorRecord(
        user_id=user.id,
        temperature=temp,
        humidity=hum,
        soil_moisture=soil_raw,
        soil_status=soil_status,
        temp_alert=temp_alert,
        soil_alert=soil_alert,
    )
    db.session.add(record)
    db.session.commit()

    return jsonify({
        'status': 'ok',
        'id': record.id,
        'soil_status': soil_status,
        'temp_alert': temp_alert,
        'soil_alert': soil_alert,
    }), 201


@app.route('/api/latest', methods=['GET'])
def api_latest():
    api_key = request.headers.get('X-API-Key') or request.args.get('api_key')
    user = User.query.filter_by(api_key=api_key).first()
    if not user:
        return jsonify({'error': 'Invalid API key'}), 403
    rec = SensorRecord.query.filter_by(user_id=user.id)\
        .order_by(SensorRecord.timestamp.desc()).first()
    if not rec:
        return jsonify({'message': 'No data yet'}), 404
    return jsonify({
        'temperature': rec.temperature,
        'humidity': rec.humidity,
        'soil_moisture': rec.soil_moisture,
        'soil_status': rec.soil_status,
        'temp_alert': rec.temp_alert,
        'soil_alert': rec.soil_alert,
        'timestamp': rec.timestamp.isoformat(),
    })


# ─── Init DB ──────────────────────────────────────────────
with app.app_context():
    db.create_all()

if __name__ == '__main__':
    app.run(debug=True, host='0.0.0.0', port=5000)
