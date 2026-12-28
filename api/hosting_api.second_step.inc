<?php
/**
 * @file
 * A person's own second step of the sign-in: whether it is on, setting it up,
 * another app, new recovery codes, switching it off.
 *
 * The steps are those of the panel's page, and so is what is stored: its own
 * forms do that. Nothing is stored before the person says that the recovery
 * codes are kept. Until then the caller holds all there is in a sealed word,
 * which only this server can read, for this person, once and for a while.
 */

module_load_include('inc', 'hosting_api', 'hosting_api.write');
module_load_include('inc', 'hosting_api', 'hosting_api.people');

/**
 * How long a sealed word is worth something, in seconds.
 */
define('HOSTING_API_SEAL_TIME', 900);

// On a panel without two-factor sign-in there is nothing to extend.
if (class_exists('TfaTotpSetup') && class_exists('TfaBasicRecoveryCodeSetup')) {

  /**
   * An app to set up whose key was made in an earlier call.
   */
  class HostingApiTotpSetup extends TfaTotpSetup {

    /**
     * Takes the key, and the code by which the app has proven itself.
     */
    public function __construct(array $context, $seed = NULL, $code = NULL) {
      parent::__construct($context);
      $this->seed = $seed === NULL ? $this->seed : $seed;
      $this->code = $code;
    }

    /**
     * The key and the address for the app.
     */
    public function toShow() {
      return array('key' => $this->seed, 'address' => $this->appLink());
    }

    /**
     * Whether a code is the app's.
     */
    public function isRight($code) {
      return $this->validate($code);
    }

    /**
     * What a person reads after a wrong code.
     */
    public function wrongWords() {
      return $this->wrongCodeMessage();
    }

    /**
     * Implements TfaSetupPluginInterface::validateSetupForm().
     *
     * The code was right in the call before; its time may be over by now.
     */
    public function validateSetupForm(array $form, array &$form_state) {
      return TRUE;
    }

  }

  /**
   * Recovery codes that were made in an earlier call.
   */
  class HostingApiRecoveryCodeSetup extends TfaBasicRecoveryCodeSetup {

    /**
     * The codes the person has.
     *
     * @var array
     */
    protected $given;

    /**
     * Takes the codes, or none to make new ones.
     */
    public function __construct(array $context, $given = NULL) {
      parent::__construct($context);
      $this->given = $given;
    }

    /**
     * The codes.
     */
    public function toShow() {
      return $this->generateCodes();
    }

    /**
     * Overrides TfaBasicRecoveryCodeSetup::generateCodes().
     */
    protected function generateCodes() {
      return $this->given === NULL ? parent::generateCodes() : $this->given;
    }

  }

}

/**
 * GET account/second-step: how it stands for the own account.
 */
function hosting_api_second_step_read($request) {
  // Where there is such a page, it is for who may open it.
  if (hosting_api_second_step_there() && !hosting_api_page_is_open('user/' . $GLOBALS['user']->uid . '/security/tfa')) {
    hosting_api_refuse('not_allowed');
  }
  return hosting_api_second_step_facts();
}

/**
 * POST account/second-step/begin: the key for the app. Nothing is stored.
 */
function hosting_api_second_step_begin($request) {
  $account = hosting_api_second_step_check_open('app-setup');
  hosting_api_second_step_check_password($request['body']);
  $plugin = new HostingApiTotpSetup(array('uid' => $account->uid));
  $show = $plugin->toShow();
  return $show + hosting_api_second_step_seal(array('step' => 'app', 'seed' => $show['key']));
}

/**
 * POST account/second-step/check: whether the app works. Nothing is stored.
 *
 * Each try counts with the codes of the sign-in form. For a first set-up the
 * recovery codes are in the answer, for the person to keep before "finish".
 */
function hosting_api_second_step_check($request) {
  $account = hosting_api_second_step_check_open('app-setup');
  $body = $request['body'];
  $wrong = array();
  if (!isset($body['address']) || !is_string($body['address']) || !filter_var($body['address'], FILTER_VALIDATE_IP)) {
    $wrong['address'] = 'This is not an IP address.';
  }
  if (!isset($body['code']) || !is_string($body['code']) || trim($body['code']) === '') {
    $wrong['code'] = 'This field is needed.';
  }
  if ($wrong) {
    hosting_api_refuse('invalid', '', $wrong);
  }
  $sealed = hosting_api_second_step_open($body, 'app');
  module_load_include('inc', 'hosting_api', 'hosting_api.session');
  hosting_api_believe_address($body['address']);
  // One try at a time, here and at the sign-in, or many at the same moment
  // would count as few.
  $lock = hosting_api_second_step_lock($account->uid);
  hosting_api_lock($lock);
  try {
    module_load_include('inc', 'tfa', 'tfa.form');
    $hit = _tfa_hit_flood(tfa_get_process($account));
    tfa_clear_context($account);
    drupal_get_messages();
    if ($hit) {
      hosting_api_refuse('too_many_attempts', 'Too many wrong codes. Try again later.');
    }
    $plugin = new HostingApiTotpSetup(array('uid' => $account->uid), $sealed['seed']);
    if (!$plugin->isRight($body['code'])) {
      tfa_count_wrong_code($account);
      hosting_api_refuse('invalid', '', array('code' => hosting_api_form_words($plugin->wrongWords())));
    }
  }
  finally {
    lock_release($lock);
  }
  $codes = NULL;
  if (!tfa_basic_enrolled($account)) {
    $recovery = new HostingApiRecoveryCodeSetup(array('uid' => $account->uid));
    $codes = $recovery->toShow();
  }
  $keep = array(
    'step' => 'finish',
    'seed' => $sealed['seed'],
    'code' => preg_replace('/\s+/', '', $body['code']),
    'codes' => $codes,
    // Whose wrong codes are forgotten when it is stored.
    'address' => ip_address(),
    'mark' => $sealed['mark'],
  );
  return array('codes' => $codes) + hosting_api_second_step_seal($keep);
}

/**
 * POST account/second-step/codes: new recovery codes. Nothing is stored, and
 * the old ones go on working, until "finish".
 */
function hosting_api_second_step_codes($request) {
  $account = hosting_api_second_step_check_open('recovery-codes');
  hosting_api_second_step_check_password($request['body']);
  $recovery = new HostingApiRecoveryCodeSetup(array('uid' => $account->uid));
  $codes = $recovery->toShow();
  return array('codes' => $codes) + hosting_api_second_step_seal(array('step' => 'finish', 'seed' => NULL, 'code' => NULL, 'codes' => $codes));
}

/**
 * POST account/second-step/finish: stores what the calls before have made.
 *
 * With another app every sign-in of the account ends, as in the panel, and
 * this one goes on under a new token, which is in this answer alone.
 */
function hosting_api_second_step_finish($request) {
  // A sign-in with the password alone waits until this is stored, and is asked
  // for a code then. Let go at the end of the request.
  module_load_include('inc', 'hosting_api', 'hosting_api.session');
  hosting_api_lock(hosting_api_second_step_lock($GLOBALS['user']->uid));
  $sealed = hosting_api_second_step_open($request['body'], 'finish');
  $app = $sealed['seed'] !== NULL;
  $account = hosting_api_second_step_check_open($app ? 'app-setup' : 'recovery-codes');
  if ($app) {
    hosting_api_believe_address($sealed['address']);
  }
  $context = array('uid' => $account->uid);
  $full = $app && $sealed['codes'] !== NULL;
  $step = $sealed['codes'] !== NULL ? 'tfa_basic_recovery_code' : 'tfa_basic_totp';
  $storage = array('full_setup' => $full, 'step' => $step);
  if ($app) {
    $storage['tfa_basic_totp'] = new TfaSetup(new HostingApiTotpSetup($context, $sealed['seed'], $sealed['code']), $context);
  }
  if ($sealed['codes'] !== NULL) {
    $storage['tfa_basic_recovery_code'] = new TfaSetup(new HostingApiRecoveryCodeSetup($context, $sealed['codes']), $context);
  }
  $before = hosting_api_second_step_mark($account);
  $values = $step === 'tfa_basic_totp' ? array('code' => $sealed['code']) : array();
  $said = hosting_api_second_step_submit('tfa_basic_setup_form', array($account, $step), $values, $step === 'tfa_basic_totp' ? t('Continue') : t('I have saved these codes'), $storage);
  $facts = hosting_api_second_step_facts();
  if (!$facts['on'] || hosting_api_second_step_mark($account) === $before) {
    throw new Exception('The set-up form of the second step stored nothing: ' . implode(' ', $said));
  }
  $once = array();
  if ($app) {
    hosting_api_person_end_sessions($account->uid);
    // The panel's own word for a new app has ended every sign-in, this one too.
    db_delete('hosting_api_token')->condition('uid', $account->uid)->execute();
    $token = bin2hex(drupal_random_bytes(32));
    db_insert('hosting_api_token')->fields(array(
      'token_hash' => hash_hmac('sha256', $token, hosting_api_box_key()),
      'uid' => $account->uid,
      'fingerprint' => hosting_api_fingerprint($account),
      'created' => $request['sign_in']->created,
      'used' => REQUEST_TIME,
    ))->execute();
    $once['token'] = $token;
  }
  return array('object' => 0, 'task' => 0, 'data' => $facts + array('warnings' => $said), 'once' => $once);
}

/**
 * POST account/second-step/off: the password alone is enough again.
 */
function hosting_api_second_step_off($request) {
  $account = $GLOBALS['user'];
  if (hosting_api_second_step_there() && tfa_basic_enrolled($account) && tfa_basic_tfa_required($account)) {
    hosting_api_refuse('not_allowed', 'This server requires two-factor sign-in of this account, so it cannot be switched off here.');
  }
  hosting_api_second_step_check_open('disable');
  hosting_api_second_step_check_is_password($request['body']);
  $said = hosting_api_second_step_submit('tfa_basic_disable_form', array($account), array('current_pass' => $request['body']['current']), t('Switch off'));
  $facts = hosting_api_second_step_facts();
  if ($facts['on']) {
    throw new Exception('The form that switches the second step off left it on: ' . implode(' ', $said));
  }
  return array('object' => 0, 'task' => 0, 'data' => $facts + array('warnings' => $said));
}

/**
 * Whether the panel has a second step at all.
 */
function hosting_api_second_step_there() {
  return function_exists('tfa_basic_enrolled') && class_exists('HostingApiTotpSetup') && variable_get('tfa_enabled', 0);
}

/**
 * How the second step stands for this person.
 */
function hosting_api_second_step_facts() {
  $account = $GLOBALS['user'];
  $there = hosting_api_second_step_there();
  $on = $there && tfa_basic_enrolled($account);
  $data = $on ? tfa_basic_get_tfa_data($account) : array();
  $codes = NULL;
  if ($on) {
    $recovery = new TfaBasicRecoveryCode(array('uid' => $account->uid));
    $codes = count($recovery->getCodes());
  }
  $path = 'user/' . $account->uid . '/security/tfa/';
  return array(
    'on' => $on,
    'since' => $on ? hosting_api_time($data['saved']) : NULL,
    'codes_left' => $codes,
    // Whether the server requires it of this person.
    'wanted' => $there && tfa_basic_tfa_required($account),
    'may_set_up' => $there && hosting_api_page_is_open($path . 'app-setup'),
    'may_switch_off' => $on && hosting_api_page_is_open($path . 'disable'),
  );
}

/**
 * Refuses who may not open one of the panel's pages for the second step.
 *
 * @return object
 *   The own account.
 */
function hosting_api_second_step_check_open($page) {
  // Two of the calls store nothing, and yet are no use while nothing can be.
  hosting_api_check_takes_changes();
  $account = $GLOBALS['user'];
  if (!hosting_api_second_step_there() || !hosting_api_page_is_open('user/' . $account->uid . '/security/tfa/' . $page)) {
    hosting_api_refuse('not_allowed');
  }
  return $account;
}

/**
 * Checks the current password for a call that is no change, and counts it with
 * the tries of those that are.
 */
function hosting_api_second_step_check_password($body) {
  $uid = $GLOBALS['user']->uid;
  // One try at a time, as with the codes.
  $lock = 'hosting_api:account:' . $uid;
  hosting_api_lock($lock);
  try {
    if (!flood_is_allowed('hosting_api_password', HOSTING_API_TRIES, HOSTING_API_TRIES_WINDOW, $uid)) {
      hosting_api_refuse('too_many_attempts', 'Too many tries. Try again later.');
    }
    flood_register_event('hosting_api_password', HOSTING_API_TRIES_WINDOW, $uid);
    hosting_api_second_step_check_is_password($body);
    flood_clear_event('hosting_api_password', $uid);
  }
  finally {
    lock_release($lock);
  }
}

/**
 * Refuses when what was sent is not the current password.
 */
function hosting_api_second_step_check_is_password($body) {
  require_once DRUPAL_ROOT . '/' . variable_get('password_inc', 'includes/password.inc');
  if (!isset($body['current']) || !is_string($body['current']) || $body['current'] === '') {
    hosting_api_refuse('invalid', '', array('current' => 'This field is needed.'));
  }
  if (!user_check_password($body['current'], $GLOBALS['user'])) {
    hosting_api_refuse('invalid', '', array('current' => 'This is not your current password.'));
  }
}

/**
 * Submits one of the panel's forms for the second step as this person.
 *
 * @return array
 *   What the panel said beside: that a mail could not be sent, say. The change
 *   stands all the same, as on the page; the caller looks whether it is there.
 */
function hosting_api_second_step_submit($form_id, $args, $values, $op, $storage = array()) {
  module_load_include('inc', 'tfa_basic', 'tfa_basic.pages');
  $state = array(
    'values' => $values + array('op' => $op),
    'programmed_bypass_access_check' => FALSE,
    'storage' => $storage,
    'build_info' => array('args' => $args),
  );
  drupal_form_submit($form_id, $state);
  if ($errors = form_get_errors()) {
    throw new Exception('The form ' . $form_id . ' refused: ' . hosting_api_form_words(implode(' ', $errors)));
  }
  return hosting_api_form_warnings();
}

/**
 * A mark of the person's password and second step: another one after any
 * change of either, which makes a sealed word from before worthless.
 */
function hosting_api_second_step_mark($account) {
  $state = array($account->uid, $account->pass);
  foreach (array('SELECT status, saved, data FROM {tfa_user_settings} WHERE uid = :uid', 'SELECT seed, created FROM {tfa_totp_seed} WHERE uid = :uid', 'SELECT id FROM {tfa_recovery_code} WHERE uid = :uid ORDER BY id') as $sql) {
    $state[] = db_query($sql, array(':uid' => $account->uid))->fetchAll(PDO::FETCH_ASSOC);
  }
  return hash_hmac('sha256', json_encode($state), hosting_api_second_step_key('mark'));
}

/**
 * A key of its own for each use, made of this server's key.
 */
function hosting_api_second_step_key($use) {
  return hash_hmac('sha256', 'hosting_api second step 1: ' . $use, hosting_api_box_key(), TRUE);
}

/**
 * Seals what the next call needs.
 *
 * @return array
 *   - setup: the sealed word.
 *   - ends: when it is worth nothing any more.
 */
function hosting_api_second_step_seal($facts) {
  $account = $GLOBALS['user'];
  $ends = REQUEST_TIME + HOSTING_API_SEAL_TIME;
  $text = json_encode($facts + array('uid' => (int) $account->uid, 'ends' => $ends, 'mark' => hosting_api_second_step_mark($account)));
  $iv = drupal_random_bytes(16);
  $hidden = openssl_encrypt($text, 'aes-256-cbc', hosting_api_second_step_key('hide'), OPENSSL_RAW_DATA, $iv);
  if ($hidden === FALSE) {
    throw new Exception('OpenSSL did not seal the set-up of a second step.');
  }
  $word = $iv . $hidden;
  $word = hash_hmac('sha256', $word, hosting_api_second_step_key('seal'), TRUE) . $word;
  return array('setup' => rtrim(strtr(base64_encode($word), '+/', '-_'), '='), 'ends' => $ends);
}

/**
 * Opens a sealed word, or refuses one that is not for this person and step.
 */
function hosting_api_second_step_open($body, $step) {
  $account = $GLOBALS['user'];
  $word = isset($body['setup']) && is_string($body['setup']) ? base64_decode(strtr($body['setup'], '-_', '+/'), TRUE) : FALSE;
  $facts = NULL;
  if ($word !== FALSE && strlen($word) > 48 && hash_equals(hash_hmac('sha256', substr($word, 32), hosting_api_second_step_key('seal'), TRUE), substr($word, 0, 32))) {
    $facts = json_decode((string) openssl_decrypt(substr($word, 48), 'aes-256-cbc', hosting_api_second_step_key('hide'), OPENSSL_RAW_DATA, substr($word, 32, 16)), TRUE);
  }
  if (!is_array($facts) || $facts['uid'] !== (int) $account->uid || $facts['step'] !== $step || $facts['ends'] <= REQUEST_TIME
    || !hosting_api_second_step_there() || !hash_equals($facts['mark'], hosting_api_second_step_mark($account))) {
    hosting_api_refuse('invalid', '', array('setup' => 'This set-up was used already, took too long, or something about the account has changed since. Begin again.'));
  }
  return $facts;
}
