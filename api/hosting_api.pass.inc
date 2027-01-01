<?php
/**
 * @file
 * From the panel into the program without a second sign-in.
 *
 * The link in the panel's header leads to an address that makes a pass, a
 * random value good for one sign-in within HOSTING_API_PASS_TIME, and sends the
 * browser on to the program with the pass in a cookie. The program gives it to
 * the interface and gets a sign-in of its own. Whatever does not hold on this
 * way ends where it did without a pass: at the program's own sign-in.
 *
 * The web server leads the panel's front page to the same address, for a
 * browser with a session that does not come from a page of the panel.
 */

/**
 * The cookie that carries a pass.
 *
 * "__Host-", because customers' sites live on names below the panel's own
 * domain: no other name can plant it. No "SESS" in it: the web server and this
 * interface know a session of the panel by that.
 */
define('HOSTING_API_PASS_COOKIE', '__Host-aegir-pass');

/**
 * Where somebody goes who is signed in to the panel and may not use the
 * program. Never the front page: the web server leads from there to here.
 *
 * BOA looks for this line in this file before it gives the web server that
 * rule, which the panel's code before it has no answer to.
 */
define('HOSTING_API_PASS_STAYS', 'user');

/**
 * Sends the browser on to the program, with a pass where there may be one.
 *
 * It ends the request, which hosting_api_init() has kept out of every cache.
 *
 * @param string $address
 *   Where the program is, or '' for nowhere.
 */
function hosting_api_pass_page($address) {
  $pass = '';
  if ($address === '' || (user_is_logged_in() && !user_access('use the panel interface'))) {
    $address = url(HOSTING_API_PASS_STAYS, array('absolute' => TRUE));
  }
  else {
    $pass = hosting_api_pass_make($address);
  }
  if ($pass !== '') {
    // Written out: setcookie() takes SameSite from PHP 7.3 on, and Drupal's
    // function for headers would replace the cookies that are set already.
    header('Set-Cookie: ' . HOSTING_API_PASS_COOKIE . '=' . $pass . '; Max-Age=' . HOSTING_API_PASS_TIME . '; Path=/; Secure; HttpOnly; SameSite=Lax', FALSE);
  }
  header('Location: ' . $address, TRUE, 303);
  drupal_exit($address);
}

/**
 * Makes a pass for who is signed in to the panel.
 *
 * @return string
 *   The pass, which is kept nowhere, or '' where there is none to give.
 */
function hosting_api_pass_make($address) {
  $account = $GLOBALS['user'];
  $own = $GLOBALS['base_root'] . '/';
  if ($_SERVER['REQUEST_METHOD'] !== 'GET' || !$account->uid
    // The cookie goes to this host alone, and over HTTPS alone.
    || strpos($own, 'https://') !== 0 || strpos($address, $own) !== 0) {
    return '';
  }
  module_load_include('inc', 'hosting_api', 'hosting_api.request');
  module_load_include('inc', 'hosting_api', 'hosting_api.write');
  $pass = bin2hex(drupal_random_bytes(32));
  $session = hosting_api_pass_session_hash();
  try {
    hosting_api_check_open_for_person(TRUE);
    $lock = hosting_api_second_step_lock($account->uid);
    hosting_api_lock($lock);
    try {
      db_delete('hosting_api_pass')->condition('created', REQUEST_TIME - HOSTING_API_PASS_TIME, '<=')->execute();
      db_insert('hosting_api_pass')->fields(array(
        'pass_hash' => hosting_api_pass_hash('pass', $pass),
        'uid' => $account->uid,
        'fingerprint' => hosting_api_fingerprint($account),
        'session_hash' => $session,
        'created' => REQUEST_TIME,
      ))->execute();
      // Asked once the row is there: a new second step ends the sessions and
      // the passes of the account, and could have done so just before.
      if (hosting_api_pass_session($account->uid, $session) === '') {
        hosting_api_pass_end($session);
        return '';
      }
    }
    finally {
      lock_release($lock);
    }
  }
  catch (HostingApiRefusal $e) {
    // The panel is closed to this person now, or the lock was not free.
    return '';
  }
  catch (PDOException $e) {
    // A standby copy, where nothing is written, or new code before its tables
    // are brought up to it.
    return '';
  }
  return $pass;
}

/**
 * POST session/pass: a pass and the visitor's address for a token.
 *
 * What a name and a password get at POST session, for the same person and after
 * the same questions but that for a code: the panel has asked who has a second
 * step for it already.
 */
function hosting_api_pass_take($request) {
  module_load_include('inc', 'hosting_api', 'hosting_api.session');
  module_load_include('inc', 'hosting_api', 'hosting_api.write');
  $body = $request['body'];
  $fields = array();
  if (!isset($body['pass']) || !is_string($body['pass']) || !preg_match('/^[0-9a-f]{64}$/D', $body['pass'])) {
    $fields['pass'] = 'This is not a pass.';
  }
  if (!isset($body['address']) || !is_string($body['address']) || !filter_var($body['address'], FILTER_VALIDATE_IP)) {
    $fields['address'] = 'This is not an IP address.';
  }
  if ($fields) {
    hosting_api_refuse('invalid', '', $fields);
  }
  hosting_api_session_check_visitor($body['address']);

  $row = FALSE;
  if (db_table_exists('hosting_api_pass')) {
    $row = db_query('SELECT * FROM {hosting_api_pass} WHERE pass_hash = :hash', array(
      ':hash' => hosting_api_pass_hash('pass', $body['pass']),
    ))->fetchObject();
  }
  if (!$row) {
    hosting_api_pass_refuse();
  }
  // As at a sign-in with a password: not while a second step is being stored.
  $lock = hosting_api_second_step_lock($row->uid);
  hosting_api_lock($lock);
  try {
    list($account, $token, $sign_in) = hosting_api_pass_sign_in($row);
  }
  finally {
    lock_release($lock);
  }
  // users.login stays as it is: this goes on with a sign-in the panel has
  // noted, and a one-time login link sent since then goes on working.
  watchdog('user', 'Session opened for %name from the panel, through the panel interface.', array('%name' => $account->name));
  return array('token' => $token) + hosting_api_session_facts($account, $sign_in);
}

/**
 * Takes a pass away and makes the sign-in it is good for.
 *
 * In one transaction: who signs out of the panel at this moment waits for its
 * end, and the new sign-in ends with the others. A refusal ends it as well, so
 * the pass is gone then too.
 *
 * @return array
 *   The account, the token and the row of the sign-in.
 */
function hosting_api_pass_sign_in($row) {
  $transaction = db_transaction();
  // Of all who come with one pass, one takes the row away.
  $taken = db_delete('hosting_api_pass')->condition('pid', $row->pid)->execute();
  if ($taken !== 1 || $row->created <= REQUEST_TIME - HOSTING_API_PASS_TIME) {
    hosting_api_pass_refuse();
  }
  $account = hosting_api_session_check_person($row->uid);
  if (!hash_equals($row->fingerprint, hosting_api_fingerprint($account)) || hosting_api_pass_session($row->uid, $row->session_hash) === '') {
    hosting_api_pass_refuse();
  }
  list($token, $sign_in) = hosting_api_session_store($account, array('session_hash' => $row->session_hash));
  return array($account, $token, $sign_in);
}

/**
 * Refuses a pass, in the same words whatever is wrong with it.
 */
function hosting_api_pass_refuse() {
  hosting_api_refuse('sign_in_failed', 'This pass is not known, was used already or took too long.');
}

/**
 * Ends the sign-ins a session of the panel has opened by a pass, and its passes.
 *
 * The passes first: one that is being used holds its row until its sign-in is
 * there to be ended.
 */
function hosting_api_pass_end($session) {
  foreach (array('hosting_api_pass', 'hosting_api_token') as $table) {
    db_delete($table)->condition('session_hash', $session)->execute();
  }
}

/**
 * Ends the session of the panel that opened a sign-in by a pass, and with it
 * what else it has opened.
 *
 * The session first: a pass that is being made asks for it once its row is
 * there.
 *
 * @return bool
 *   Whether there was a session to end.
 */
function hosting_api_pass_end_panel($sign_in) {
  $number = hosting_api_pass_session($sign_in->uid, $sign_in->session_hash);
  $ended = $number !== '' && db_delete('sessions')->condition('ssid', $number)->execute();
  hosting_api_pass_end($sign_in->session_hash);
  return $ended;
}

/**
 * The session of this request, as the tables of this module keep it.
 */
function hosting_api_pass_session_hash() {
  return hosting_api_pass_hash('session', drupal_session_id(session_id()));
}

/**
 * The number of a session of the panel, as Drupal's table has it, or '' for one
 * that has ended.
 *
 * That of a session over HTTPS: nobody gets a pass over HTTP.
 */
function hosting_api_pass_session($uid, $session) {
  foreach (db_query('SELECT ssid FROM {sessions} WHERE uid = :uid', array(':uid' => $uid))->fetchCol() as $number) {
    if (hash_equals($session, hosting_api_pass_hash('session', $number))) {
      return $number;
    }
  }
  return '';
}

/**
 * What a table keeps of a pass, or of the number of a session of the panel.
 *
 * Made with this server's key: a row opens nothing, here or on another server.
 */
function hosting_api_pass_hash($what, $value) {
  return hash_hmac('sha256', $what . ':' . $value, hosting_api_box_key());
}
