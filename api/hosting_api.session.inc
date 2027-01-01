<?php
/**
 * @file
 * Signing in and out through the panel interface.
 */

/**
 * POST session: a name, a password and the visitor's address for a token.
 *
 * An account with a second step gives a code as well: the one of its app, or a
 * recovery code. One that has to have a second step and has none signs in to set
 * it up, and to nothing else. The token is shown this once. The table keeps only
 * its hash.
 */
function hosting_api_session_start($request) {
  $body = $request['body'];
  $fields = array();
  foreach (array('name', 'password', 'address') as $name) {
    if (!isset($body[$name]) || !is_string($body[$name]) || trim($body[$name]) === '') {
      $fields[$name] = 'This field is needed.';
    }
  }
  if (!isset($fields['address']) && !filter_var($body['address'], FILTER_VALIDATE_IP)) {
    $fields['address'] = 'This is not an IP address.';
  }
  if (!isset($fields['name']) && !drupal_validate_utf8($body['name'])) {
    $fields['name'] = 'This is not a user name.';
  }
  if (isset($body['code']) && !is_string($body['code'])) {
    $fields['code'] = 'This is not a code.';
  }
  if ($fields) {
    hosting_api_refuse('invalid', '', $fields);
  }

  hosting_api_session_check_visitor($body['address']);
  $uid = hosting_api_check_password($body['name'], $body['password']);
  $account = hosting_api_session_check_person($uid);
  // Not while a second step is being stored: that ends the sign-ins there are,
  // and one that had asked for no code would come behind it.
  module_load_include('inc', 'hosting_api', 'hosting_api.write');
  $lock = hosting_api_second_step_lock($account->uid);
  hosting_api_lock($lock);
  try {
    // Last, because a right code is used up by it.
    hosting_api_check_second_factor($account, isset($body['code']) ? $body['code'] : '');
    list($token, $row) = hosting_api_session_store($account);
  }
  finally {
    lock_release($lock);
  }

  // As Drupal does at every sign-in: a one-time login link sent before it
  // stops working.
  db_update('users')
    ->fields(array('login' => REQUEST_TIME, 'access' => REQUEST_TIME))
    ->condition('uid', $account->uid)
    ->execute();
  watchdog('user', 'Session opened for %name through the panel interface.', array('%name' => $account->name));

  return array('token' => $token) + hosting_api_session_facts($account, $row);
}

/**
 * Refuses a sign-in for where it comes from, before anything about a person.
 */
function hosting_api_session_check_visitor($address) {
  // A sign-in writes its row and counts failed attempts: without either there
  // is none.
  if (hosting_panel_write_refusal() === 'standby') {
    hosting_api_refuse('standby');
  }
  hosting_api_believe_address($address);
  if (drupal_is_denied(ip_address())) {
    // An address this panel blocks never sees its login form either.
    hosting_api_refuse('sign_in_failed');
  }
}

/**
 * Refuses a sign-in of who may not have one now, whatever they have shown.
 *
 * @return object
 *   The account, as whom the call goes on.
 */
function hosting_api_session_check_person($uid) {
  $account = hosting_api_act_as($uid);
  if (!$account) {
    // Blocked: the right password does not say so to a stranger.
    hosting_api_refuse('sign_in_failed');
  }
  if (!user_access('use the panel interface')) {
    hosting_api_refuse('not_allowed', 'This account may not use the panel interface.');
  }
  hosting_api_check_open_for_person(TRUE);
  return $account;
}

/**
 * Stores a new sign-in.
 *
 * @param array $more
 *   What its row holds beside. Named only where there is something to hold: the
 *   panel runs new code before its tables are brought up to it.
 *
 * @return array
 *   The token, which is kept nowhere, and the row.
 */
function hosting_api_session_store($account, $more = array()) {
  $token = bin2hex(drupal_random_bytes(32));
  $row = array(
    'token_hash' => hash_hmac('sha256', $token, hosting_api_box_key()),
    'uid' => $account->uid,
    'fingerprint' => hosting_api_fingerprint($account),
    'created' => REQUEST_TIME,
    'used' => REQUEST_TIME,
  ) + $more;
  db_insert('hosting_api_token')->fields($row)->execute();
  return array($token, (object) $row);
}

/**
 * GET session: who is signed in.
 */
function hosting_api_session_read($request) {
  return hosting_api_session_facts($GLOBALS['user'], $request['sign_in']);
}

/**
 * POST session/end: signs out. The token opens nothing afterwards.
 *
 * A sign-in the panel opened by a pass takes that session of the panel along:
 * it would open the next one as soon as somebody comes by the front page.
 */
function hosting_api_session_end($request) {
  if (hosting_panel_write_refusal() === 'standby') {
    // The row would stay, and with it the sign-in.
    hosting_api_refuse('standby');
  }
  $sign_in = $request['sign_in'];
  db_delete('hosting_api_token')->condition('tid', $sign_in->tid)->execute();
  $panel = FALSE;
  // No such column where new code runs before its tables are brought up to it.
  if (!empty($sign_in->session_hash)) {
    module_load_include('inc', 'hosting_api', 'hosting_api.pass');
    $panel = hosting_api_pass_end_panel($sign_in);
  }
  watchdog('user', 'Session closed for %name through the panel interface.', array('%name' => $GLOBALS['user']->name));
  // Whether the session of the panel ended as well.
  return array('signed_out' => TRUE, 'panel' => $panel);
}

/**
 * What a person is told about their own account and sign-in.
 */
function hosting_api_session_facts($account, $sign_in) {
  module_load_include('inc', 'hosting_api', 'hosting_api.client');
  if (hosting_api_lacks_second_step($account)) {
    // Its token opens nothing that this could tell about, and the password alone
    // is not enough to read the address in the account.
    $facts = array('only' => 'second_step', 'clients' => array(), 'may' => (object) array()) + hosting_api_session_times($account, $sign_in);
    unset($facts['user']['mail']);
    return $facts;
  }
  module_load_include('inc', 'hosting_api', 'hosting_api.platform');
  $clients = array();
  foreach (array_keys(hosting_get_client_from_user($account->uid)) as $nid) {
    $client = hosting_api_reference($nid);
    if ($client) {
      $client['nid'] = (int) $nid;
      $clients[] = $client;
    }
  }
  return array(
    // Whether the sign-in is good for one thing alone.
    'only' => NULL,
    // The person's own clients.
    'clients' => $clients,
    // Which of the panel's lists are open to this person.
    'may' => array(
      'list_sites' => user_access('view site'),
      'make_site' => hosting_menu_access('site', 'site'),
      // One task for several sites at once.
      'bulk' => user_access('view site') && user_access('administer sites'),
      'list_tasks' => user_access('access task logs'),
      'list_platforms' => user_access('view platform'),
      'bulk_platforms' => (bool) hosting_api_platform_bulk_types(),
      'make_platform' => hosting_api_page_is_open('node/add/platform'),
      'list_clients' => user_access('view client'),
      'make_client' => hosting_api_page_is_open('node/add/client'),
      'list_people' => hosting_api_page_is_open('admin/people'),
      'change_name' => user_access('change own username') || user_access('administer users'),
    ),
  ) + hosting_api_session_times($account, $sign_in);
}

/**
 * Who a sign-in belongs to, and until when it lasts.
 */
function hosting_api_session_times($account, $sign_in) {
  return array(
    'user' => array(
      'uid' => (int) $account->uid,
      'name' => $account->name,
      'mail' => $account->mail,
    ),
    'signed_in' => (int) $sign_in->created,
    // The same: a sign-in lasts as long as one in the panel, used or not.
    'ends_without_a_call' => (int) $sign_in->created + HOSTING_API_TOTAL,
    'ends_at_the_latest' => (int) $sign_in->created + HOSTING_API_TOTAL,
  );
}

/**
 * Checks a name and a password as the panel's login form does.
 *
 * The one place of the interface where a password is checked. It runs Drupal's
 * own steps of that form, so the attempts of both are counted together, stop
 * at the same limits and are logged alike. Call hosting_api_believe_address()
 * first, or every visitor counts as one.
 *
 * @return int
 *   The account's number; whether it is blocked is for the caller to see.
 */
function hosting_api_check_password($name, $password) {
  $state = array('values' => array('name' => $name, 'pass' => $password));
  user_login_authenticate_validate(array(), $state);
  user_login_final_validate(array(), $state);
  // The form's own words, with links to its pages, are not for this answer.
  form_clear_error();
  drupal_get_messages();
  if (!empty($state['uid'])) {
    return (int) $state['uid'];
  }
  hosting_api_refuse(isset($state['flood_control_triggered']) ? 'too_many_attempts' : 'sign_in_failed');
}

/**
 * Takes the visitor's address from the program that called.
 *
 * Every call comes from the server itself; only the program knows whose
 * browser is behind it, and its key is why it is believed.
 */
function hosting_api_believe_address($address) {
  $kept = &drupal_static('ip_address');
  // In the one spelling a web server gives an address: an IPv4 address written
  // as IPv6 is an IPv4 address.
  $packed = inet_pton($address);
  if (strlen($packed) == 16 && strpos($packed, str_repeat("\0", 10) . "\xff\xff") === 0) {
    $packed = substr($packed, 12);
  }
  $kept = inet_ntop($packed);
}

/**
 * The second step of a sign-in, on a panel that has one.
 *
 * The check is the module's own, at the limits of the panel's code form. Of a
 * module that does not offer it to other sign-ins nothing is known here, and
 * this interface must not be the way around it: then nobody signs in.
 */
function hosting_api_check_second_factor($account, $code) {
  if (!module_exists('tfa') && !module_exists('tfa_basic')) {
    return;
  }
  $said = function_exists('tfa_basic_check_sign_in') ? tfa_basic_check_sign_in($account, $code) : '';
  // What it had to say to a person on a page is not for this answer.
  drupal_get_messages();
  switch ($said) {
    case 'right':
      return;

    case 'needed':
      hosting_api_refuse('second_factor_needed', 'This account signs in with a code as well: the one its app shows now, or a recovery code.');

    case 'wrong':
      hosting_api_refuse('second_factor_needed', 'The code is wrong or was used already.', array('code' => 'This code is wrong or was used already.'));

    case 'too many':
      hosting_api_refuse('too_many_attempts', 'Too many wrong codes. Try again later.');

    case 'not set up':
      // The token opens nothing but the set-up, see hosting_api_resume_sign_in().
      return;

    default:
      hosting_api_refuse('second_factor_needed', 'The second step of the sign-in cannot be checked here. Sign in to the control panel itself.');
  }
}
